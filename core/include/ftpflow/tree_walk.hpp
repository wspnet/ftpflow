// ftpflow -- directory tree walking for recursive transfers.
// Part of core.lib: pure C++17 + Win32, no Qt.
//
// Produces a flat, depth-first list of entries with paths relative to the
// walk root (forward slashes on every platform, remote included):
//
//   ""            <- never emitted; files land at "name",
//                   nested files at "dir/name", "a/b/c.txt", ...
//
// Local walks use Win32 directly (the vfs_local backend is page-oriented
// for UI). Both a streaming form (per-entry callback, used by transfers so
// a large tree starts moving before the scan finishes) and a collecting
// form (sorted vector, used by tar packing / recursive deletion) share the
// same traversal. Remote walks drive an open session (SFTP readdir / FTP
// LIST) and do NOT follow directory symlinks -- a link lands in the list
// as a plain entry so the transfer layer can decide (SFTP reads follow the
// link server-side).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "ftpflow/ftp_session.hpp"
#include "ftpflow/sftp_session.hpp"

namespace ftpflow {

struct TreeEntry {
    std::string relPath;      // relative to the walk root, '/'-separated
    bool isDir = false;
    std::uint64_t size = 0;   // files; symlinks may report 0
};

// Streaming sink: invoked ONCE PER ENTRY, as soon as that entry is
// discovered (depth-first), rather than after the whole tree has been
// collected. Directory entries arrive before their children. Returning
// false stops the walk immediately -- used for cooperative abort during a
// long remote scan. An empty sink is allowed (walk still runs).
using TreeWalkSink = std::function<bool(const TreeEntry&)>;

// ---- Streaming walks -----------------------------------------------------
// Used by TransferQueue::enqueueTree so the first files can be handed to
// the workers while the walk is still listing the rest of the tree.
// Returns false only on a HARD failure (root missing / unreadable / session
// not open / root listing failed). A sink-requested early stop is NOT a
// failure; callers detect it through their own abort flag. Per-entry
// errors are reported through `error` but the walk continues (best effort).
bool walkLocalTree(const std::string& rootDir, const TreeWalkSink& sink,
                   std::string* error = nullptr);

bool walkRemoteTree(SftpSession& sftp, const std::string& rootDir,
                    const TreeWalkSink& sink, std::string* error = nullptr);

bool walkRemoteTree(FtpSession& ftp, const std::string& rootDir,
                    const TreeWalkSink& sink, std::string* error = nullptr);

// ---- Collecting walks (backward compatible) ------------------------------
// Same traversal, but materializes a flat vector sorted by relPath. Used
// by dir_archive (tar order), recursive deletion (deepest-first via a
// reverse iteration) and the tests. Implemented on top of the streaming
// forms so both paths cannot drift apart.
// Returns false on a hard failure as above.
bool walkLocalTree(const std::string& rootDir, std::vector<TreeEntry>& out,
                   std::string* error = nullptr);

bool walkRemoteTree(SftpSession& sftp, const std::string& rootDir,
                    std::vector<TreeEntry>& out, std::string* error = nullptr);

bool walkRemoteTree(FtpSession& ftp, const std::string& rootDir,
                    std::vector<TreeEntry>& out, std::string* error = nullptr);

// Joins a walk root and a relative path with '/' (root keeps its own
// style: "C:/x/y" or "/remote/root"). Empty rel -> root unchanged.
std::string joinTreePath(const std::string& root, const std::string& rel);

}  // namespace ftpflow
