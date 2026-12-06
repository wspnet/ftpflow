// ftpflow -- virtual file system types shared by every backend.
// Part of core.lib: pure C++17, no Qt, no third-party dependencies.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ftpflow {

enum class BackendKind : std::uint8_t {
    Local,   // Win32 local filesystem
    Ftp,     // plain FTP / FTPS via libcurl
    Sftp,    // SFTP via libssh2
};

enum class EntryType : std::uint8_t {
    File,
    Directory,
    Symlink,
    Other,
};

// What a symlink points at. FTP LIST/MLSD cannot resolve the target (it
// only carries the link text), while SFTP can stat() through the link.
// Unknown is treated optimistically by the UI: a probe listing decides
// whether the link opens as a folder, and never turns into a bogus
// "download a file that is actually a folder" job.
enum class LinkTargetKind : std::uint8_t {
    Unknown = 0,
    File,
    Directory,
};

// One directory entry. Kept small and value-semantic so a listing of
// 100k entries stays cache friendly (blueprint perf budget: 10w rows).
struct Entry {
    std::string name;
    std::uint64_t size = 0;
    std::int64_t mtimeUnix = 0;   // seconds since epoch
    EntryType type = EntryType::Other;
    std::uint32_t permissions = 0;
    // Symlink metadata; only meaningful when type == Symlink. linkTarget is
    // the raw "usr/bin" from a Unix "bin -> usr/bin" LIST line (may be empty
    // when the backend does not expose it) and is shown in a tooltip.
    LinkTargetKind linkKind = LinkTargetKind::Unknown;
    std::string linkTarget;
};

// A real directory, or a symlink whose target was *resolved* to a directory.
// Used wherever "treat this row as a folder" affects transfers, deletion and
// drag payloads. FTP leaves links Unknown and therefore stays conservative;
// SFTP resolves them exactly.
inline bool isNavigableDir(const Entry& e) {
    return e.type == EntryType::Directory ||
           (e.type == EntryType::Symlink &&
            e.linkKind == LinkTargetKind::Directory);
}

// Folder-like for display: real directories plus every symlink whose target
// is not known to be a plain file (an unresolved link is drawn as a folder
// shortcut, matching `ls -l` / Explorer). Also used for the sort group.
inline bool isFolderLike(const Entry& e) {
    return e.type == EntryType::Directory ||
           (e.type == EntryType::Symlink &&
            e.linkKind != LinkTargetKind::File);
}

// First byte of a Unix `LIST -l` permission string -> entry type. Returns
// false for anything that is not a Unix line (DOS listings start with a
// digit, "total N" with 't', stray junk), so the caller can try the DOS
// parser instead. Linux special files (char/block devices, sockets, FIFOs,
// doors) must NOT be dropped: they are perfectly valid directory entries.
inline bool unixListType(char c0, EntryType* out) {
    if (!out) return false;
    switch (c0) {
        case 'd': *out = EntryType::Directory; return true;
        case 'l': *out = EntryType::Symlink;   return true;
        case '-': *out = EntryType::File;      return true;
        case 'c': case 'b': case 's': case 'p': case 'D':
            *out = EntryType::Other;           return true;
        default: return false;
    }
}

// Split a Unix LIST symlink name "bin -> usr/bin": `name` becomes just
// "bin" and `target` receives "usr/bin". Only call this for Symlink rows.
// Both the spaced " -> " and the bare "->" forms are accepted, and a name
// that genuinely contains an arrow without a link target is left alone.
inline void splitSymlinkName(std::string& name, std::string* target) {
    if (target) target->clear();
    std::size_t arrow = name.find(" -> ");
    std::size_t skip = 4;
    if (arrow == std::string::npos) {
        arrow = name.find("->");
        skip = 2;
    }
    if (arrow == std::string::npos || arrow == 0) return;
    if (target) {
        std::size_t b = arrow + skip;
        while (b < name.size() && (name[b] == ' ' || name[b] == '\t')) ++b;
        std::size_t last = name.find_last_not_of(" \t\r\n");
        if (last != std::string::npos && last >= b)
            *target = name.substr(b, last - b + 1);
    }
    std::size_t end = arrow;
    while (end > 0 && (name[end - 1] == ' ' || name[end - 1] == '\t')) --end;
    name.resize(end);
}

// What a backend can actually do. The UI disables operations that are
// not supported instead of failing after a click (blueprint section 03).
struct Capabilities {
    bool structuredListing = false;  // MLSD (FTP) / readdir attrs (SFTP)
    bool utf8Paths = false;
    bool resume = false;             // REST / SFTP offset+append
    bool chmod = false;
    bool symlinkFollow = false;
    bool execChannel = false;        // SSH exec: the compression fast path
    bool timestampSubSecond = false;
};

// Directory page, fetched with a cursor held by the backend (never shipped
// wholesale to the UI layer).
struct ListingPage {
    std::vector<Entry> entries;
    std::string cursor;     // opaque continuation token
    bool hasMore = false;
};

// Result of stat-ing a single remote file: size plus last-modified time.
// Used for same-name conflict detection (Smart policy uses size only, then
// compares actual bytes; mtime is informational and deliberately ignored).
// A backend that cannot report mtime leaves mtimeUnix == 0 ("unknown").
struct RemoteStat {
    bool exists = false;
    bool isDir = false;
    std::uint64_t size = 0;
    std::int64_t mtimeUnix = 0;   // seconds since epoch; 0 = unknown
};

}  // namespace ftpflow
