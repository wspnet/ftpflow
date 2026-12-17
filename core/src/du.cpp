// ftpflow -- remote directory disk-usage implementation.
#include "ftpflow/du.hpp"

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace ftpflow {

namespace {

// Builds a DuResult by streaming a TreeWalkSink. The sink returns false
// (stop) when `cancel` is set, which walkRemoteTree treats as a clean early
// stop -- we translate that into DuResult::canceled rather than an error.
struct Accumulator {
    std::uint64_t bytes = 0;
    std::uint64_t files = 0;
    std::uint64_t dirs = 0;
    std::uint64_t symlinks = 0;
    DuCancel* cancel = nullptr;
    const DuProgress* progress = nullptr;

    bool onEntry(const TreeEntry& e) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return false;
        if (e.isDir) {
            ++dirs;
        } else {
            ++files;
            bytes += e.size;
        }
        if (progress && *progress) (*progress)(files, bytes);
        return true;
    }
};

DuResult finish(Accumulator& acc, bool canceled, const std::string& error) {
    DuResult r;
    r.bytes = acc.bytes;
    r.files = acc.files;
    r.dirs = acc.dirs;
    r.canceled = canceled;
    r.error = error;
    return r;
}

}  // namespace

DuResult duRemote(SftpSession& sftp, const std::string& rootDir,
                  const DuProgress& progress, DuCancel* cancel) {
    Accumulator acc;
    acc.cancel = cancel;
    acc.progress = &progress;
    std::string err;
    // sink returns false to stop early; walkRemoteTree still reports the
    // hard-failure (root missing / session not open) through `err`.
    const bool ok = walkRemoteTree(sftp, rootDir,
        [&acc](const TreeEntry& e) { return acc.onEntry(e); }, &err);
    const bool canceled = cancel && cancel->load(std::memory_order_relaxed);
    DuResult r = finish(acc, canceled, std::string());
    // walkRemoteTree only fails hard when the ROOT cannot be listed. A
    // nested listing failure is best-effort (recorded in `err` but the walk
    // continues), so keep the partial totals and downgrade it to a warning.
    if (!ok && !canceled) r.error = err.empty() ? "walk failed" : err;
    else if (ok && !err.empty()) r.warning = err;
    return r;
}

DuResult duRemote(FtpSession& ftp, const std::string& rootDir,
                  const DuProgress& progress, DuCancel* cancel) {
    Accumulator acc;
    acc.cancel = cancel;
    acc.progress = &progress;
    std::string err;
    const bool ok = walkRemoteTree(ftp, rootDir,
        [&acc](const TreeEntry& e) { return acc.onEntry(e); }, &err);
    const bool canceled = cancel && cancel->load(std::memory_order_relaxed);
    DuResult r = finish(acc, canceled, std::string());
    if (!ok && !canceled) r.error = err.empty() ? "walk failed" : err;
    else if (ok && !err.empty()) r.warning = err;
    return r;
}

DuResult duRemoteParallel(const SftpSessionFactory& factory,
                          const std::string& rootDir, unsigned workers,
                          const DuProgress& progress, DuCancel* cancel) {
    if (!factory) {
        DuResult r;
        r.error = "no session factory";
        return r;
    }
    if (workers <= 1) {
        auto sftp = factory(0);
        if (!sftp) {
            DuResult r;
            r.error = "sftp session open failed";
            return r;
        }
        return duRemote(*sftp, rootDir, progress, cancel);
    }

    // A shared accumulator, guarded by a mutex. Directory fan-out happens at
    // the top level: enumerate rootDir on the calling thread, then hand each
    // immediate subdirectory to a worker. This bounds the number of sessions
    // and keeps work-stealing simple; nested levels recurse within the
    // worker on its own session (streaming, so still O(1) memory per worker).
    //
    // The win is in many sibling directories -- a deep single-branch tree
    // (one huge dir chain) gains nothing from parallel workers anyway.
    struct Shared {
        std::mutex mu;
        std::uint64_t bytes = 0;
        std::uint64_t files = 0;
        std::uint64_t dirs = 0;
        std::uint64_t symlinks = 0;
        std::atomic<bool> stop{false};
    };
    auto shared = std::make_shared<Shared>();
    if (cancel && cancel->load(std::memory_order_relaxed)) shared->stop = true;

    // Merge one worker's subtree into the shared accumulator, then invoke
    // the progress callback once (throttling is the caller's job).
    auto merge = [&shared, &progress](const DuResult& sub) {
        std::lock_guard<std::mutex> lk(shared->mu);
        shared->bytes += sub.bytes;
        shared->files += sub.files;
        shared->dirs += sub.dirs;
        shared->symlinks += sub.symlinks;
        if (progress) progress(shared->files, shared->bytes);
    };

    // Enumerate the root first to discover immediate children.
    std::unique_ptr<SftpSession> rootSess = factory(0);
    if (!rootSess) {
        DuResult r;
        r.error = "sftp session open failed";
        return r;
    }
    ListingPage rootPage = rootSess->list(rootDir);
    if (rootPage.entries.empty() && !rootPage.cursor.empty()) {
        DuResult r;
        r.error = "list " + rootDir + ": " + rootPage.cursor;
        return r;
    }

    std::vector<std::string> subdirs;
    for (const Entry& e : rootPage.entries) {
        if (e.name == "." || e.name == "..") continue;
        if (e.type == EntryType::Directory) {
            subdirs.push_back(joinTreePath(rootDir, e.name));
        } else {
            ++shared->files;
            shared->bytes += e.size;
            if (progress) progress(shared->files, shared->bytes);
        }
    }

    const std::size_t n = subdirs.size();
    std::atomic<std::size_t> next{0};

    // Worker body: pull a subdirectory index, walk it on a fresh session,
    // merge the result. The shared stop flag aborts outstanding work.
    auto workerBody = [&]() {
        std::unique_ptr<SftpSession> sftp;
        for (;;) {
            if (shared->stop.load(std::memory_order_relaxed)) return;
            const std::size_t i = next.fetch_add(1);
            if (i >= n) return;
            if (!sftp) sftp = factory(0);
            if (!sftp) {
                DuResult sub;
                sub.error = "sftp session open failed";
                merge(sub);
                shared->stop = true;
                return;
            }
            Accumulator acc;
            acc.cancel = &shared->stop;
            std::string err;
            const bool ok = walkRemoteTree(*sftp, subdirs[i],
                [&acc](const TreeEntry& e) { return acc.onEntry(e); }, &err);
            DuResult sub = finish(acc, shared->stop.load(), err);
            if (!ok && !sub.canceled)
                sub.error = err.empty() ? "walk failed" : err;
            merge(sub);
            if (sub.canceled) shared->stop = true;
        }
    };

    const unsigned w = static_cast<unsigned>(std::min<std::size_t>(
        workers, std::max<std::size_t>(n, 1)));
    std::vector<std::thread> pool;
    pool.reserve(w);
    for (unsigned i = 0; i < w; ++i) pool.emplace_back(workerBody);
    for (std::thread& t : pool) t.join();

    DuResult r;
    {
        std::lock_guard<std::mutex> lk(shared->mu);
        r.bytes = shared->bytes;
        r.files = shared->files;
        r.dirs = shared->dirs;
        r.symlinks = shared->symlinks;
    }
    r.canceled = shared->stop.load();
    if (cancel && cancel->load(std::memory_order_relaxed)) r.canceled = true;
    return r;
}

}  // namespace ftpflow
