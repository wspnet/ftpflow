// ftpflow -- remote directory disk-usage (du) measurement.
// Part of core.lib: pure C++17 + Win32, no Qt.
//
// Goal: report how much space a remote directory tree occupies without
// transferring a single byte of file data. The walk is metadata-only
// (SFTP readdir attrs / FTP LIST), so the cost is dominated by round-trips,
// not bandwidth -- which is exactly what the fast paths below optimize.
//
// High-performance design points:
//   * Streaming accumulation. The result is built by summing file sizes as
//     entries stream past the sink -- O(1) memory, O(n) time, no sort. The
//     collecting walkRemoteTree (which materializes + sorts every entry) is
//     deliberately NOT used: sorting is pure waste when all we want is a
//     grand total.
//   * Cooperative cancel. A caller-owned atomic is polled between entries so
//     a long scan can be aborted without dropping the session.
//   * Optional parallel enumeration (SFTP). Fanning directory reads across
//     worker threads hides the per-directory readdir latency that dominates
//     a deep tree; each worker opens its own SftpSession on the same
//     endpoint, and the caller supplies a factory so it stays backend-safe.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "ftpflow/ftp_session.hpp"
#include "ftpflow/sftp_session.hpp"
#include "ftpflow/tree_walk.hpp"

namespace ftpflow {

// Accumulated result of a du() scan.
struct DuResult {
    std::uint64_t bytes = 0;      // summed regular-file sizes
    std::uint64_t files = 0;      // number of regular files seen
    std::uint64_t dirs = 0;       // number of subdirectories entered
    std::uint64_t symlinks = 0;   // symlinks (counted, not followed, size 0)
    bool canceled = false;        // stop was requested before completion
    std::string error;            // non-empty on a hard failure (root unreadable)
    // Non-empty when the walk succeeded but some NESTED directory could not
    // be listed (e.g. a transient 425 mid-scan). walkRemoteTree is
    // best-effort for nested failures, so the totals above are a lower bound
    // -- surface this as a warning instead of discarding the whole result.
    std::string warning;
    bool ok() const { return error.empty() && !canceled; }
};

// Progress callback, invoked from the worker thread(s): (files seen so far,
// bytes accumulated so far). Throttle downstream.
using DuProgress = std::function<void(std::uint64_t files, std::uint64_t bytes)>;

// Cancellation token: polled between entries. Pass nullptr for no cancel.
using DuCancel = std::atomic<bool>;

// ---- Single-session streaming (works for both FTP and SFTP) --------------
// Sums `rootDir`'s tree by streaming walkRemoteTree. Never sorts, never
// materializes the entry list. `progress` fires per entry (throttle it
// yourself); `cancel` aborts early and sets DuResult::canceled.
DuResult duRemote(SftpSession& sftp, const std::string& rootDir,
                  const DuProgress& progress = {},
                  DuCancel* cancel = nullptr);

DuResult duRemote(FtpSession& ftp, const std::string& rootDir,
                  const DuProgress& progress = {},
                  DuCancel* cancel = nullptr);

// ---- Parallel SFTP --------------------------------------------------------
// Fan directory enumeration across `workers` threads to hide readdir
// latency on deep trees. Each worker opens its own session from `factory`;
// `cancel` (shared) aborts the whole scan. Falls back to the single-session
// path when workers <= 1 or the factory is empty. Best effort: a worker
// that fails to open is reported but does not fail the scan.
//
// The factory receives a 0-based worker index and must return a freshly
// opened, connected SftpSession (move-only). It is called once per worker.
using SftpSessionFactory =
    std::function<std::unique_ptr<SftpSession>(std::size_t workerIndex)>;

DuResult duRemoteParallel(const SftpSessionFactory& factory,
                          const std::string& rootDir, unsigned workers,
                          const DuProgress& progress = {},
                          DuCancel* cancel = nullptr);

}  // namespace ftpflow
