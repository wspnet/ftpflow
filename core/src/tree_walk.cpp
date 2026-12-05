// ftpflow -- directory tree walking implementation.
#include "ftpflow/tree_walk.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <utility>

namespace ftpflow {

namespace {

// UTF-8 <-> wide helpers (same policy as vfs_local: the process runs in
// the system code page, we widen at the Win32 boundary).
std::wstring toWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(),
                                      nullptr, 0);
    std::wstring w((std::size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::string toUtf8(const wchar_t* w, int n) {
    if (n <= 0) return std::string();
    const int m = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0,
                                      nullptr, nullptr);
    std::string s((std::size_t)m, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, n, &s[0], m, nullptr, nullptr);
    return s;
}

// Stop propagates all the way out of the recursive walk: the sink asked us
// to abort (e.g. the GUI's emergency stop during a long remote scan).
enum class WalkFlow { Continue, Stop };

WalkFlow emit(const TreeWalkSink& sink, const TreeEntry& e) {
    if (!sink) return WalkFlow::Continue;
    return sink(e) ? WalkFlow::Continue : WalkFlow::Stop;
}

TreeEntry makeEntry(std::string rel, bool isDir, std::uint64_t size) {
    TreeEntry e;
    e.relPath = std::move(rel);
    e.isDir = isDir;
    e.size = size;
    return e;
}

WalkFlow walkLocalDir(const std::string& dirRel, const std::wstring& dirWide,
                      const TreeWalkSink& sink, std::string* error) {
    const std::wstring pattern = dirWide + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        if (error) *error = "cannot enumerate " + dirRel;
        return WalkFlow::Continue;   // best effort: keep the parent walk
    }
    WalkFlow flow = WalkFlow::Continue;
    do {
        const std::string name = toUtf8(fd.cFileName, lstrlenW(fd.cFileName));
        if (name == "." || name == "..") continue;
        const std::string rel =
            dirRel.empty() ? name : dirRel + "/" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            // Junctions/reparse points: skip to avoid loops.
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            flow = emit(sink, makeEntry(rel, true, 0));
            if (flow == WalkFlow::Stop) break;
            flow = walkLocalDir(rel, dirWide + L"\\" + fd.cFileName,
                                sink, error);
            if (flow == WalkFlow::Stop) break;
        } else {
            const std::uint64_t size =
                ((std::uint64_t)fd.nFileSizeHigh << 32) |
                (std::uint64_t)fd.nFileSizeLow;
            flow = emit(sink, makeEntry(rel, false, size));
            if (flow == WalkFlow::Stop) break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return flow;
}

// `rootFailed` is non-null only for the outermost call: a nested listing
// failure is recorded in `error` but must NOT fail the whole walk (the old
// best-effort contract that recursive deletion relies on).
WalkFlow walkSftpDir(SftpSession& sftp, const std::string& dirAbs,
                     const std::string& dirRel, const TreeWalkSink& sink,
                     std::string* error, bool* rootFailed) {
    ListingPage page = sftp.list(dirAbs);
    // Failure contract: empty entries + non-empty cursor carrying the
    // message; an empty directory yields empty entries + empty cursor.
    if (page.entries.empty() && !page.cursor.empty()) {
        if (error) *error = "list " + dirAbs + ": " + page.cursor;
        if (rootFailed) *rootFailed = true;
        return WalkFlow::Continue;
    }
    for (const Entry& e : page.entries) {
        if (e.name == "." || e.name == "..") continue;
        const std::string rel =
            dirRel.empty() ? e.name : dirRel + "/" + e.name;
        if (e.type == EntryType::Directory) {
            if (emit(sink, makeEntry(rel, true, 0)) == WalkFlow::Stop)
                return WalkFlow::Stop;
            if (walkSftpDir(sftp, joinTreePath(dirAbs, e.name), rel, sink,
                            error, nullptr) == WalkFlow::Stop)
                return WalkFlow::Stop;
        } else {
            // Files and symlinks both land as entries; SFTP reads follow
            // links server-side, which is what a transfer wants.
            if (emit(sink, makeEntry(rel, false, e.size)) == WalkFlow::Stop)
                return WalkFlow::Stop;
        }
    }
    return WalkFlow::Continue;
}

WalkFlow walkFtpDir(FtpSession& ftp, const std::string& dirAbs,
                    const std::string& dirRel, const TreeWalkSink& sink,
                    std::string* error, bool* rootFailed) {
    ListingPage page = ftp.list(dirAbs);
    if (page.entries.empty() && !ftp.lastError().empty()) {
        if (error) *error = "list " + dirAbs + ": " + ftp.lastError();
        if (rootFailed) *rootFailed = true;
        return WalkFlow::Continue;
    }
    for (const Entry& e : page.entries) {
        if (e.name == "." || e.name == "..") continue;
        const std::string rel =
            dirRel.empty() ? e.name : dirRel + "/" + e.name;
        if (e.type == EntryType::Directory) {
            if (emit(sink, makeEntry(rel, true, 0)) == WalkFlow::Stop)
                return WalkFlow::Stop;
            if (walkFtpDir(ftp, joinTreePath(dirAbs, e.name), rel, sink,
                           error, nullptr) == WalkFlow::Stop)
                return WalkFlow::Stop;
        } else {
            if (emit(sink, makeEntry(rel, false, e.size)) == WalkFlow::Stop)
                return WalkFlow::Stop;
        }
    }
    return WalkFlow::Continue;
}

void sortEntries(std::vector<TreeEntry>& out) {
    std::sort(out.begin(), out.end(),
              [](const TreeEntry& a, const TreeEntry& b) {
                  return a.relPath < b.relPath;
              });
}

}  // namespace

// ---- streaming forms -----------------------------------------------------

bool walkLocalTree(const std::string& rootDir, const TreeWalkSink& sink,
                   std::string* error) {
    const std::wstring root = toWide(rootDir);
    const DWORD attrs = GetFileAttributesW(root.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        if (error) *error = "not a directory: " + rootDir;
        return false;
    }
    walkLocalDir("", root, sink, error);
    return true;   // a sink-requested stop is not a walk failure
}

bool walkRemoteTree(SftpSession& sftp, const std::string& rootDir,
                    const TreeWalkSink& sink, std::string* error) {
    if (!sftp.isOpen()) {
        if (error) *error = "sftp session not open";
        return false;
    }
    bool rootFailed = false;
    walkSftpDir(sftp, rootDir, "", sink, error, &rootFailed);
    return !rootFailed;
}

bool walkRemoteTree(FtpSession& ftp, const std::string& rootDir,
                    const TreeWalkSink& sink, std::string* error) {
    if (!ftp.isOpen()) {
        if (error) *error = "ftp session not open";
        return false;
    }
    bool rootFailed = false;
    walkFtpDir(ftp, rootDir, "", sink, error, &rootFailed);
    return !rootFailed;
}

// ---- collecting forms ----------------------------------------------------
// Thin wrappers over the streaming walks: same traversal, plus sort. Kept
// sorted so tar packing and deepest-first deletion keep their old order.

bool walkLocalTree(const std::string& rootDir, std::vector<TreeEntry>& out,
                   std::string* error) {
    out.clear();
    const bool ok = walkLocalTree(rootDir,
        [&out](const TreeEntry& e) { out.push_back(e); return true; }, error);
    sortEntries(out);
    return ok;
}

bool walkRemoteTree(SftpSession& sftp, const std::string& rootDir,
                    std::vector<TreeEntry>& out, std::string* error) {
    out.clear();
    const bool ok = walkRemoteTree(sftp, rootDir,
        [&out](const TreeEntry& e) { out.push_back(e); return true; }, error);
    sortEntries(out);
    return ok;
}

bool walkRemoteTree(FtpSession& ftp, const std::string& rootDir,
                    std::vector<TreeEntry>& out, std::string* error) {
    out.clear();
    const bool ok = walkRemoteTree(ftp, rootDir,
        [&out](const TreeEntry& e) { out.push_back(e); return true; }, error);
    sortEntries(out);
    return ok;
}

std::string joinTreePath(const std::string& root, const std::string& rel) {
    if (rel.empty()) return root;
    std::string r = root;
    while (!r.empty() && r.back() == '/') r.pop_back();
    if (r.empty()) return "/" + rel;
    return r + "/" + rel;
}

}  // namespace ftpflow
