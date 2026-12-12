// ftpflow -- concurrent transfer queue implementation.
#include "ftpflow/transfer_queue.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <sys/stat.h>

#include "ftpflow/transfer_journal.hpp"
#include "ftpflow/text_codec.hpp"
#include "ftpflow/tree_walk.hpp"
#include "ftpflow/dir_archive.hpp"
#include "ftpflow/shell_quote.hpp"

namespace ftpflow {

const char* transferPriorityName(TransferPriority priority) {
    switch (priority) {
        case TransferPriority::Highest: return "最高";
        case TransferPriority::High: return "高";
        case TransferPriority::Medium: return "中";
        case TransferPriority::Low: return "低";
    }
    return "中";
}

int transferPriorityRank(TransferPriority priority) {
    // Keep the ordering explicit rather than relying on the enum's
    // underlying values; Highest must sort before High before Medium/Low.
    switch (priority) {
        case TransferPriority::Highest: return 4;
        case TransferPriority::High: return 3;
        case TransferPriority::Medium: return 2;
        case TransferPriority::Low: return 1;
    }
    return 2;
}

namespace {

// UTF-8 -> wide (Win32 boundary; same policy as vfs_local).
std::wstring toWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(),
                                      nullptr, 0);
    std::wstring w((std::size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::string asciiLower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// A cached SFTP session must never retain a progress callback that captures
// a finished job's stack frame. `reset()` also makes it safe to release the
// session object before this scope ends.
struct SftpProgressScope {
    SftpSession* session = nullptr;
    ~SftpProgressScope() { reset(); }
    void reset() {
        if (session) session->setProgressCallback(nullptr);
        session = nullptr;
    }
};

bool sameSshEndpoint(const SshEndpoint& a, const SshEndpoint& b,
                     const std::vector<std::string>& ta,
                     const std::vector<std::string>& tb) {
    return a.host == b.host && a.port == b.port && a.user == b.user &&
           a.password == b.password &&
           a.privateKeyPem == b.privateKeyPem &&
           a.privateKeyPassphrase == b.privateKeyPassphrase &&
           a.sftpCommand == b.sftpCommand && ta == tb;
}

// Defined in the directory-archive section below (same unnamed namespace,
// just a later block). One-shot remote capability probe, cached per host
// for the process lifetime. Declared here so runJob() can downgrade a
// Compress verdict before emitting Started.
bool remoteHasZstd(const SshEndpoint& ep,
                   const std::vector<std::string>& trusted,
                   HostKeyPolicy hkPolicy);

// mkdir -p for the LOCAL PARENT of a file path. Both '/' and '\\' are
// accepted: TransferRequest mixes Qt-style ('/') and Win32-style ('\\')
// paths, and a pure-Win32 path used to make find_last_of('/') return npos.
// With npos, the old `i <= last` loop was effectively unbounded and indexed
// past the string (UB, and substr() throwing out_of_range out of a worker
// thread -> std::terminate -> the whole GUI disappears).
//
// The FINAL path component is the file itself and must NEVER be created as
// a directory: creating it is exactly how a downloaded "xxx.conf" turns
// into a folder named "xxx.conf".
void ensureLocalParentDir(const std::string& localPath) {
    const std::size_t last = localPath.find_last_of("/\\");
    if (last == std::string::npos || last == 0) return;  // no parent to build
    // Create every prefix ending at a separator BEFORE the final one.
    for (std::size_t i = 1; i < last; ++i) {
        if (localPath[i] != '/' && localPath[i] != '\\') continue;
        const std::string seg = localPath.substr(0, i);
        if (seg.size() < 2 || seg.back() == ':') continue;
        CreateDirectoryW(toWide(seg).c_str(), nullptr);
    }
    // The direct parent itself (may contain mixed separators).
    CreateDirectoryW(toWide(localPath.substr(0, last)).c_str(), nullptr);
}

// True when the destination already exists AND is a directory. _wfopen()
// with "wb" cannot open a directory, so a same-named folder must be
// rejected with a clear message instead of an opaque "cannot open local".
bool localPathIsDirectory(const std::string& utf8Path) {
    if (utf8Path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(toWide(utf8Path).c_str());
    return attrs != INVALID_FILE_ATTRIBUTES &&
           (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

using RemoteDirSet = std::unordered_set<std::string>;

// Scope key so two different sites in the same queue never share a "this
// directory already exists" result.
std::string remoteDirScope(const TransferRequest& req) {
    if (req.protocol == BackendKind::Ftp)
        return "ftp|" + req.ftp.host + ":" +
               std::to_string(req.ftp.port) + "|" + req.ftp.user;
    return "sftp|" + req.ssh.host + ":" +
           std::to_string(req.ssh.port) + "|" + req.ssh.user;
}

// Queue order: priority descending, then original enqueue order. Using the
// job id as the tie-breaker (rather than stable_sort over the current queue)
// is important: if a Medium job is promoted to High and later demoted back
// to Medium, it must still return BEHIND its same-priority peers.
template <class JobPtr>
bool jobComesBefore(const JobPtr& a, const JobPtr& b) {
    const int ar = transferPriorityRank(a->priority);
    const int br = transferPriorityRank(b->priority);
    if (ar != br) return ar > br;
    return a->id < b->id;
}

// Insert into an already sorted queue in O(log n) searches. The deque still
// moves pointers on insertion, but avoids re-sorting a huge restored queue
// for every 64-file streaming batch. Templates keep TransferQueue::Job
// private; the pointer type is deduced at each member call site.
template <class JobPtr>
auto insertJobLocked(std::deque<JobPtr>& queue, const JobPtr& job)
    -> typename std::deque<JobPtr>::iterator {
    return queue.insert(
        std::upper_bound(queue.begin(), queue.end(), job, jobComesBefore<JobPtr>),
        job);
}

// mkdir -p over the remote parent chain (FTP flavor). The set is shared by
// all workers: a 3,000-file upload used to issue MKD for every path prefix
// of EVERY file (~10,000 control-channel round trips, almost all answering
// "550 already exists"). Now each prefix is attempted at most once per
// endpoint. Failures are still ignored (existing dirs / permissions), just
// as before -- the transfer itself is the real check.
void ensureRemoteDirFtp(FtpSession& ftp, const std::string& remotePath,
                        const std::string& scope, std::mutex& mu,
                        RemoteDirSet& done) {
    std::size_t pos = 0;
    while ((pos = remotePath.find('/', pos + 1)) != std::string::npos) {
        const std::string prefix = remotePath.substr(0, pos);
        if (prefix.size() < 2 || prefix.back() == ':' || prefix == "/")
            continue;
        // Mark AND create under the same lock. A "mark first, create
        // outside the lock" version has a nasty race: worker A marks /a
        // and is still waiting for MKD /a, while worker B sees /a marked,
        // marks /a/b as done and tries (and fails) to create it before
        // its parent exists. Then nobody ever retries it. Serializing the
        // first creation of each prefix also guarantees parents are made
        // before children. Only a few dozen distinct dirs exist in a big
        // tree, so holding the lock for one round trip is cheap.
        std::lock_guard<std::mutex> lk(mu);
        if (done.insert(scope + "|" + prefix).second)
            ftp.mkdir(prefix);
    }
}

// mkdir -p over the remote parent chain (SFTP flavor, same contract).
void ensureRemoteDirSftp(SftpSession& sftp, const std::string& remotePath,
                         const std::string& scope, std::mutex& mu,
                         RemoteDirSet& done) {
    std::size_t pos = 0;
    while ((pos = remotePath.find('/', pos + 1)) != std::string::npos) {
        const std::string prefix = remotePath.substr(0, pos);
        if (prefix.size() < 2 || prefix.back() == ':' || prefix == "/")
            continue;
        // Same atomic mark-and-create as the FTP flavor (parent-before-child
        // guarantee across workers).
        std::lock_guard<std::mutex> lk(mu);
        if (done.insert(scope + "|" + prefix).second)
            sftp.mkdir(prefix, 0755);
    }
}

// Identity of an FTP endpoint. A reused control connection is only valid
// for the exact same server / credentials / encoding.
std::string ftpEndpointKey(const FtpOptions& o) {
    return o.host + ":" + std::to_string(o.port) + "|" + o.user + "|" +
           (o.tls ? "T" : "-") + (o.implicitTls ? "I" : "-") + "|" +
           o.initialPath + "|" + o.encoding;
}

// isTransientFtpError() is defined just below the anonymous namespace so it
// can be exposed for unit tests (see tests/test_transfer_queue.cpp).

// Interruptible backoff: a retry must not keep the emergency brake waiting.
bool waitRetryMs(int ms, const std::atomic<bool>& stopping,
                 const TransferControl& ctl) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (stopping.load(std::memory_order_relaxed) ||
            ctl.cancel.load(std::memory_order_relaxed)) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return true;
}

// Throttled progress emitter: computes speed from wall-clock deltas and
// drops events that arrive faster than the configured interval. The final
// update of a job always passes through (force = true).
class ProgressGate {
public:
    explicit ProgressGate(int minIntervalMs)
        : minMs_(minIntervalMs), lastEmit_(std::chrono::steady_clock::now()) {}

    // Returns true when this update should be delivered to the caller.
    bool pass(bool force = false) {
        const auto now = std::chrono::steady_clock::now();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - lastEmit_).count();
        if (!force && ms < minMs_) return false;
        lastElapsedMs_ = ms > 0 ? ms : 1;
        lastEmit_ = now;
        return true;
    }

    double intervalSeconds() const { return lastElapsedMs_ / 1000.0; }

private:
    int minMs_;
    std::int64_t lastElapsedMs_ = 0;
    std::chrono::steady_clock::time_point lastEmit_;
};

// Builds the stage-3 FileProbe (32B head + head/mid/tail 3x64 KiB) from a
// local file. Best effort: missing file -> empty probe (funnel says Store).
FileProbe probeLocalFile(const std::string& path) {
    FileProbe probe;
    probe.fileName = path;
    struct _stat64 st{};
    if (_wstat64(toWide(path).c_str(), &st) != 0) return probe;
    probe.fileSize = (std::uint64_t)st.st_size;
    std::FILE* f = openLocalFile(path, "rb");
    if (!f) return probe;

    constexpr __int64 kWin = 64 * 1024;
    const __int64 size = (__int64)st.st_size;
    const __int64 mid = size / 2;
    const __int64 tail = size > kWin ? size - kWin : 0;
    for (__int64 off : {(__int64)0, mid, tail}) {
        if (off < 0 || off >= size) continue;
        _fseeki64(f, off, SEEK_SET);
        std::vector<std::uint8_t> buf(kWin);
        const std::size_t got = std::fread(buf.data(), 1, kWin, f);
        if (off == 0) probe.head.assign(buf.begin(), buf.begin() + (got < 32 ? got : 32));
        probe.sample.insert(probe.sample.end(), buf.data(), buf.data() + got);
    }
    std::fclose(f);
    return probe;
}

// {file} -> "<remote>" (same quoting as the ssh push CLI path).
// append=true swaps the default template for its >> variant (resume mode);
// caller-supplied templates are used verbatim.
std::string buildPushCommand(const TransferRequest& req, bool append) {
    std::string tmpl;
    if (req.pushCommandTemplate.empty()) {
        tmpl = append ? sshDefaultPushAppendTemplate()
                      : sshDefaultPushCommandTemplate();
    } else {
        tmpl = req.pushCommandTemplate;
    }
    std::string cmd = tmpl;
    // POSIX-safe quoting: the remote shell must see the path as one literal
    // word. The old inline `"\"" + path + "\""` let $/backtick/quote in a
    // filename run commands on the server.
    const std::string quoted = shellQuote(req.remotePath);
    for (std::size_t pos; (pos = cmd.find("{file}")) != std::string::npos;) {
        cmd.replace(pos, 6, quoted);
    }
    return cmd;
}

std::uint64_t localFileSize(const std::string& path) {
    struct _stat64 st{};
    return _wstat64(toWide(path).c_str(), &st) == 0
        ? (std::uint64_t)st.st_size : 0;
}

// Stat a LOCAL file (UTF-8 path) into a RemoteStat-compatible shape so the
// conflict policy can compare local vs remote uniformly.
RemoteStat localStat(const std::string& path) {
    RemoteStat s;
    struct _stat64 st{};
    if (_wstat64(toWide(path).c_str(), &st) == 0) {
        s.exists = true;
        s.isDir = (st.st_mode & _S_IFDIR) != 0;
        s.size = (std::uint64_t)st.st_size;
        s.mtimeUnix = (std::int64_t)st.st_mtime;
    }
    return s;
}

// Stat the request's remote path using the worker's already-authenticated
// session. Opening a fresh connection per file just to stat the target was a
// major source of SSH handshake storms on throttled servers. Best effort: on
// any failure `out` keeps exists == false (treated as "no conflict").
RemoteStat remoteStatFor(const TransferRequest& req,
                         FtpSession* ftp, SftpSession* sftp) {
    RemoteStat s;
    if (req.protocol == BackendKind::Ftp) {
        if (ftp) {
            FtpResult r = ftp->stat(req.remotePath, &s);
            (void)r;
        }
    } else {
        if (sftp) {
            SftpResult r = sftp->stat(req.remotePath, &s);
            (void)r;
        }
    }
    return s;
}

}  // namespace

bool compressNeedsStoreFallback(TransferMode mode, bool customPushTemplate,
                                bool remoteHasZstd) {
    // Only the auto-chosen default agent depends on a system `zstd`. A
    // custom template may point at any agent the user deployed, so we must
    // not downgrade it based on a probe of `zstd` itself.
    return mode == TransferMode::Compress && !customPushTemplate &&
           !remoteHasZstd;
}

// Only transient network faults are worth an automatic retry. Auth errors,
// bad URLs, local IO errors and explicit cancels must fail immediately.
//
// Exposed (declared in transfer_queue.hpp) so the regression test can pin
// down the exact case that broke real downloads: libcurl reports truncation
// as "Transferred a partial file" (lower-case p), while the old check looked
// for "Partial file" (upper-case P) and therefore NEVER retried it. Users
// saw a row go straight to Failed and had to click "reset and requeue"
// manually -- which just hit the same congested server again.
bool isTransientFtpError(const FtpResult& r) {
    if (r.ok() || r.status == FtpStatus::Canceled) return false;
    if (r.status == FtpStatus::AuthFailed ||
        r.status == FtpStatus::BadUrl ||
        r.status == FtpStatus::EngineUnavailable) return false;

    // Prefer the raw CURLE code: it is version independent, unlike the
    // human-readable wording. Numeric constants keep core free of a direct
    // libcurl header dependency (see curl/curl.h for the values).
    switch (r.curlCode) {
        case 7:   // CURLE_COULDNT_CONNECT
        case 8:   // CURLE_FTP_WEIRD_SERVER_REPLY
        case 10:  // CURLE_FTP_ACCEPT_FAILED
        case 12:  // CURLE_FTP_ACCEPT_TIMEOUT
        case 15:  // CURLE_FTP_CANT_GET_HOST
        case 16:  // CURLE_FTP_PORT_FAILED
        case 18:  // CURLE_PARTIAL_FILE -- truncated download / upload
        case 28:  // CURLE_OPERATION_TIMEDOUT
        case 52:  // CURLE_GOT_NOTHING
        case 55:  // CURLE_SEND_ERROR
        case 56:  // CURLE_RECV_ERROR
            return true;
        default: break;
    }

    // Fallback for results built without a curl code and for future libcurl
    // wordings: ASCII-lowercase substring match (case-insensitive).
    const std::string m = asciiLower(r.message);
    return m.find("timeout") != std::string::npos ||
           m.find("timed out") != std::string::npos ||
           m.find("couldn't connect") != std::string::npos ||
           m.find("failed to connect") != std::string::npos ||
           m.find("connection reset") != std::string::npos ||
           m.find("connection refused") != std::string::npos ||
           m.find("recv failure") != std::string::npos ||
           m.find("send failure") != std::string::npos ||
           m.find("response timeout") != std::string::npos ||
           m.find("partial file") != std::string::npos;
}

// libssh2 transport-level errors (socket disconnect/send/recv/timeout).
// These numeric values come from libssh2.h; keeping them here avoids making
// every translation unit that uses core depend on the libssh2 headers.
bool isTransportLibssh2Error(int code) {
    return code == -13 ||  // LIBSSH2_ERROR_SOCKET_DISCONNECT
           code == -7  ||  // LIBSSH2_ERROR_SOCKET_SEND
           code == -43 ||  // LIBSSH2_ERROR_SOCKET_RECV
           code == -30;    // LIBSSH2_ERROR_SOCKET_TIMEOUT
}

bool hasTransientTransportWording(const std::string& message) {
    const std::string m = asciiLower(message);
    // A wrong custom SFTP startup command is a configuration error, not a
    // network fault. Retrying it only creates more handshakes.
    if (m.find("check --sftp-cmd") != std::string::npos) return false;
    return m.find("failed getting banner") != std::string::npos ||
           m.find("banner") != std::string::npos ||
           m.find("timeout") != std::string::npos ||
           m.find("timed out") != std::string::npos ||
           m.find("status message") != std::string::npos ||
           m.find("socket") != std::string::npos ||
           m.find("connection reset") != std::string::npos ||
           m.find("connection refused") != std::string::npos ||
           m.find("connection lost") != std::string::npos ||
           m.find("disconnect") != std::string::npos ||
           m.find("recv failure") != std::string::npos ||
           m.find("send failure") != std::string::npos ||
           m.find("failed to connect") != std::string::npos ||
           m.find("couldn't connect") != std::string::npos ||
           m.find("session not open") != std::string::npos;
}

bool isTransientSftpError(const SftpResult& r) {
    if (r.ok() || r.status == SftpStatus::Canceled) return false;
    switch (r.status) {
        case SftpStatus::EngineUnavailable:
        case SftpStatus::HostKeyRejected:
        case SftpStatus::AuthFailed:
        case SftpStatus::NotFound:
            return false;
        case SftpStatus::ConnectFailed:
        case SftpStatus::HandshakeFailed:
            return true;
        default:
            break;
    }
    return isTransportLibssh2Error(r.libssh2Errno) ||
           hasTransientTransportWording(r.message);
}

bool isTransientSshError(const SshResult& r) {
    if (r.ok() || r.status == SshStatus::Canceled) return false;
    switch (r.status) {
        case SshStatus::EngineUnavailable:
        case SshStatus::HostKeyRejected:
        case SshStatus::AuthFailed:
            return false;
        case SshStatus::ConnectFailed:
        case SshStatus::HandshakeFailed:
            return true;
        default:
            break;
    }
    return isTransportLibssh2Error(r.libssh2Errno) ||
           hasTransientTransportWording(r.message);
}

void throttle(const TransferControl* ctl, std::uint64_t bytes) {
    if (!ctl || bytes == 0) return;
    const std::uint64_t limit = ctl->rate.bytesPerSecLimit.load();
    if (limit == 0) return;
    const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    // (Re)open the accounting window; every backend calls this between chunks
    // so the window naturally slides forward with actual transfer progress.
    if (ctl->rate.windowStartUs == 0) ctl->rate.windowStartUs = (std::uint64_t)now;
    ctl->rate.windowBytes += bytes;

    // Expected elapsed µs for the bytes credited so far at `limit` B/s.
    const double expectedUs =
        (double)ctl->rate.windowBytes * 1000000.0 / (double)limit;
    const std::uint64_t elapsedUs =
        (std::uint64_t)now - ctl->rate.windowStartUs;
    if ((double)elapsedUs >= expectedUs) {
        // We're on pace (or behind); reset the window so the limiter doesn't
        // accumulate credit and later sleep in one huge burst.
        ctl->rate.windowStartUs = (std::uint64_t)now;
        ctl->rate.windowBytes = 0;
        return;
    }
    const std::uint64_t sleepUs = (std::uint64_t)expectedUs - elapsedUs;
    std::this_thread::sleep_for(std::chrono::microseconds(sleepUs));
    // Re-anchor the window at "now + slept" for the next chunk.
    ctl->rate.windowStartUs = (std::uint64_t)now + sleepUs;
    ctl->rate.windowBytes = 0;
}

TransferQueue::TransferQueue(unsigned workers, int progressMinIntervalMs)
    : progressMinIntervalMs_(progressMinIntervalMs) {
    if (workers == 0) workers = 1;
    if (workers > 64) workers = 64;
    workerTarget_.store(workers);
    // Fixed-size slots: each worker touches only its own index, so no lock
    // is needed and the vector never reallocates while workers are running.
    ftpSlots_.resize(64);
    sftpSlots_.resize(64);
    for (unsigned i = 0; i < workers; ++i) {
        workers_.emplace_back([this, i] { workerLoop(static_cast<int>(i)); });
    }
}

TransferQueue::~TransferQueue() { shutdown(); }

FtpResult TransferQueue::ftpSessionFor(int workerIndex,
                                       const FtpOptions& opt,
                                       FtpSession** out) {
    if (out) *out = nullptr;
    if (workerIndex < 0 ||
        workerIndex >= static_cast<int>(ftpSlots_.size()))
        return {FtpStatus::IoError, "invalid ftp worker index"};

    FtpSlot& slot = ftpSlots_[static_cast<std::size_t>(workerIndex)];
    const std::string key = ftpEndpointKey(opt);
    if (slot.session && slot.endpointKey == key) {
        // Reuse the live control connection: no new TCP handshake, no
        // USER/PASS, no PWD probe for this file. Never carry a callback
        // from the previous job -- it captures stack objects that are gone.
        slot.session->setProgressCallback(nullptr);
        if (out) *out = slot.session.get();
        return {};
    }
    slot.session.reset();   // closes the previous connection
    auto fresh = std::make_unique<FtpSession>();
    const FtpResult r = fresh->open(opt);
    if (!r.ok()) {
        slot.endpointKey.clear();
        return r;
    }
    slot.endpointKey = key;
    slot.session = std::move(fresh);
    if (out) *out = slot.session.get();
    return {};
}

void TransferQueue::releaseFtpSession(int workerIndex) {
    if (workerIndex < 0 ||
        workerIndex >= static_cast<int>(ftpSlots_.size())) return;
    FtpSlot& slot = ftpSlots_[static_cast<std::size_t>(workerIndex)];
    slot.session.reset();
    slot.endpointKey.clear();
}

SftpResult TransferQueue::sftpSessionFor(
        int workerIndex, const SshEndpoint& ep,
        const std::vector<std::string>& trusted, HostKeyPolicy policy,
        const TransferControl* ctl, int maxOpenAttempts,
        const std::function<void(int, int)>& onRetry,
        SftpSession** out) {
    if (out) *out = nullptr;
    if (workerIndex < 0 ||
        workerIndex >= static_cast<int>(sftpSlots_.size()))
        return {SftpStatus::IoError, "invalid sftp worker index"};
    if (maxOpenAttempts < 1) maxOpenAttempts = 1;
    if (maxOpenAttempts > 5) maxOpenAttempts = 5;

    SftpSlot& slot = sftpSlots_[static_cast<std::size_t>(workerIndex)];
    if (slot.session && slot.policy == policy &&
        sameSshEndpoint(slot.endpoint, ep, slot.trustedHostKeyHex, trusted) &&
        slot.session->isOpen() && !slot.session->connectionLost()) {
        // Never carry a callback from the previous job into the next one.
        slot.session->setProgressCallback(nullptr);
        if (out) *out = slot.session.get();
        return {};
    }
    slot.session.reset();   // close a half-dead or mismatched session

    SftpResult last{SftpStatus::IoError, "sftp open did not run"};
    for (int attempt = 0; attempt < maxOpenAttempts; ++attempt) {
        if (stopping_.load(std::memory_order_relaxed) ||
            (ctl && ctl->cancel.load(std::memory_order_relaxed)))
            return {SftpStatus::Canceled, "canceled"};
        auto fresh = std::make_unique<SftpSession>(policy);
        std::string acceptedKey;   // TOFU is handled by the GUI connection
        last = fresh->open(ep, trusted, &acceptedKey);
        if (last.ok()) {
            slot.endpoint = ep;
            slot.trustedHostKeyHex = trusted;
            slot.policy = policy;
            slot.session = std::move(fresh);
            if (out) *out = slot.session.get();
            return {};
        }
        if (!isTransientSftpError(last) ||
            attempt + 1 >= maxOpenAttempts) break;
        if (onRetry) onRetry(attempt, maxOpenAttempts - 1);
        TransferControl dummyCtl;
        const int delayMs = 900 + attempt * 1600;   // 0.9 s, 2.5 s
        if (!waitRetryMs(delayMs, stopping_, ctl ? *ctl : dummyCtl))
            return {SftpStatus::Canceled, "canceled during sftp retry"};
    }
    slot.endpoint = SshEndpoint{};
    slot.trustedHostKeyHex.clear();
    return last;
}

void TransferQueue::releaseSftpSession(int workerIndex) {
    if (workerIndex < 0 ||
        workerIndex >= static_cast<int>(sftpSlots_.size())) return;
    SftpSlot& slot = sftpSlots_[static_cast<std::size_t>(workerIndex)];
    // Callers clear any progress callback BEFORE getting here; resetting the
    // object then destroys no stack-capturing std::function.
    slot.session.reset();
    slot.endpoint = SshEndpoint{};
    slot.trustedHostKeyHex.clear();
}

void TransferQueue::clearRemoteDirCache() {
    std::lock_guard<std::mutex> lk(remoteDirMu_);
    remoteDirsReady_.clear();
}

void TransferQueue::setEventCallback(EventCallback cb) {
    std::lock_guard<std::mutex> lk(mu_);
    onEvent_ = std::move(cb);
}

void TransferQueue::setJournal(std::string journalPath) {
    std::lock_guard<std::mutex> lk(mu_);
    if (journalPath.empty()) {
        journal_.reset();
    } else {
        journal_ = std::make_unique<TransferJournal>(std::move(journalPath));
    }
}

std::size_t TransferQueue::restore(
        std::string* error, std::function<void(TransferRequest&)> cred) {
    if (!journal_ || !journal_->enabled()) return 0;
    std::vector<JournalRecord> recs;
    std::string err;
    if (!journal_->load(recs, &err)) {
        if (error) *error = err;
        return 0;
    }
    std::size_t restored = 0;
    for (const JournalRecord& rec : recs) {
        TransferRequest req = TransferJournal::toRequest(rec);
        req.resume = true;              // byte-exact continuation
        if (cred) cred(req);
        const std::uint64_t newId = enqueue(std::move(req));
        if (newId != 0) {
            ++restored;
            // Drop the replayed record: enqueue() already journaled the
            // re-born job under its new id. Leaving the old record behind
            // would resurrect it again on every following launch.
            std::string jerr;
            journal_->remove(rec.jobId, &jerr);
        }
    }
    return restored;
}

std::uint64_t TransferQueue::enqueue(TransferRequest req) {
    auto job = std::make_shared<Job>();
    job->req = std::move(req);
    job->ctl.rate.bytesPerSecLimit = rateLimit_.load();   // inherit global cap
    std::uint64_t id = 0;
    TransferRequest snapshot;   // copy for the journal (req is moved below)
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (stopping_.load()) return 0;
        id = nextId_++;
        job->id = id;
        snapshot = job->req;
        all_.push_back(job);
        insertJobLocked(queue_, job);
    }
    // Persist BEFORE waking a worker, so the journal is complete by the
    // time the job can reach a terminal state and be trimmed.
    if (journal_ && journal_->enabled()) {
        std::lock_guard<std::mutex> lk(journalMu_);
        std::string err;
        journal_->add(TransferJournal::fromRequest(id, snapshot), &err);
    }
    // Announce the newly queued job immediately so the UI can list every
    // pending file up front (rather than only once a worker starts it).
    TransferEvent qe;
    qe.kind = TransferEvent::Kind::Queued;
    qe.jobId = id;
    qe.state = TransferState::Queued;
    qe.localPath = snapshot.localPath;
    qe.remotePath = snapshot.remotePath;
    qe.direction = snapshot.direction;
    qe.mode = snapshot.mode;
    qe.priority = TransferPriority::Medium;
    emitEvent(qe);
    cvPop_.notify_one();
    return id;
}

std::vector<std::uint64_t> TransferQueue::enqueueBatch(
    std::vector<TransferRequest> reqs,
    const std::shared_ptr<std::atomic<bool>>& abort) {
    std::vector<std::uint64_t> ids;
    ids.reserve(reqs.size());
    if (reqs.empty()) return ids;

    // Commit everything under one lock, but keep a shared_ptr to each job so
    // we can emit events outside the lock (emitEvent re-locks mu_).
    std::vector<std::shared_ptr<Job>> added;
    added.reserve(reqs.size());
    std::vector<JournalRecord> jrecs;
    const bool journaling = journal_ && journal_->enabled();
    if (journaling) jrecs.reserve(reqs.size());

    {
        std::lock_guard<std::mutex> lk(mu_);
        // Checked under mu_ on purpose: cancelAll() also runs under mu_, so
        // a folder scan cannot slip a fresh batch in after the emergency
        // brake has already drained the queue.
        if (stopping_.load() ||
            (abort && abort->load(std::memory_order_relaxed))) {
            ids.assign(reqs.size(), 0);
            return ids;
        }
        for (auto& req : reqs) {
            auto job = std::make_shared<Job>();
            job->req = std::move(req);
            job->ctl.rate.bytesPerSecLimit = rateLimit_.load();
            job->id = nextId_++;
            ids.push_back(job->id);
            if (journaling)
                jrecs.push_back(
                    TransferJournal::fromRequest(job->id, job->req));
            all_.push_back(job);
            added.push_back(job);
        }
        // Every newly created job starts at Medium with increasing ids, so
        // the batch is one contiguous sorted run. Find its insertion point
        // once instead of re-sorting the entire pending queue.
        const auto pos = std::upper_bound(queue_.begin(), queue_.end(),
                                          added.front(),
                                          jobComesBefore<std::shared_ptr<Job>>);
        queue_.insert(pos, added.begin(), added.end());
    }

    // One journal write for the whole batch (persist before waking workers).
    if (journaling && !jrecs.empty()) {
        std::lock_guard<std::mutex> lk(journalMu_);
        std::string err;
        journal_->addBatch(jrecs, &err);
    }

    // Announce each freshly queued job, then wake the workers once.
    for (const auto& job : added) {
        TransferEvent qe;
        qe.kind = TransferEvent::Kind::Queued;
        qe.jobId = job->id;
        qe.state = TransferState::Queued;
        qe.localPath = job->req.localPath;
        qe.remotePath = job->req.remotePath;
        qe.direction = job->req.direction;
        qe.mode = job->req.mode;
        qe.priority = TransferPriority::Medium;
        emitEvent(qe);
    }
    cvPop_.notify_all();
    return ids;
}

std::uint64_t TransferQueue::retry(std::uint64_t jobId, ConflictPolicy conflict) {
    std::shared_ptr<Job> src;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& j : all_) {
            if (j->id == jobId) { src = j; break; }
        }
        if (!src) {
            for (const auto& j : doneCache_) {
                if (j->id == jobId) { src = j; break; }
            }
        }
        if (!src) {
            // Failed rows can outlive the small doneCache_ window by a long
            // margin in a 7,000-file batch; they live here until the user
            // removes them or the queue shuts down.
            for (const auto& j : failedCache_) {
                if (j->id == jobId) { src = j; break; }
            }
        }
        if (!src) return 0;
        // Check the state under the same lock that owns the lookup so a
        // concurrent terminal transition cannot slip between the two.
        const TransferState s = src->state.load();
        if (s != TransferState::Failed && s != TransferState::Canceled &&
            s != TransferState::Skipped)
            return 0;
    }
    // Fresh copy of the ORIGINAL request: the retry talks to the same
    // endpoint with the same credentials, never to whatever the caller is
    // looking at now. Restart from scratch (resume=false): a Skipped job's
    // destination holds unrelated content and must not be appended to.
    TransferRequest req = src->req;
    req.conflict = conflict;
    req.resume = false;
    return enqueue(std::move(req));
}

std::vector<std::uint64_t> TransferQueue::enqueueTree(
    TransferRequest rootTemplate, std::string* error,
    TreeEnqueueProgress onProgress) {
    std::vector<std::uint64_t> ids;
    std::string walkErr;
    const bool upload =
        rootTemplate.direction == TransferDirection::Upload;
    bool aborted = false;

    // Micro-batches: the first files become transferable almost immediately
    // without paying one lock + one journal write per file (which would be
    // the bottleneck on a 100k-file tree). 64 files OR 150 ms means even a
    // sparse remote tree with one file per directory starts quickly instead
    // of waiting for the last LIST round-trip.
    constexpr std::size_t kBatchFiles = 64;
    const auto kBatchMaxAge = std::chrono::milliseconds(150);
    std::vector<TransferRequest> pending;
    pending.reserve(kBatchFiles);
    auto lastFlush = std::chrono::steady_clock::now();
    std::size_t queuedTotal = 0;

    // Hands one batch to the queue. enqueueBatch() emits the Queued events
    // and wakes the workers, so the first batch starts transferring while
    // the walk is still listing the remaining directories.
    auto flush = [&]() {
        if (pending.empty()) return;
        if (aborted) { pending.clear(); return; }
        std::vector<TransferRequest> batchReqs;
        batchReqs.swap(pending);
        pending.reserve(kBatchFiles);
        // abort is re-checked INSIDE enqueueBatch() while it holds mu_.
        const auto batchIds = enqueueBatch(std::move(batchReqs),
                                           rootTemplate.enqueueAbort);
        lastFlush = std::chrono::steady_clock::now();
        if (!batchIds.empty() && batchIds.front() == 0) {
            // Queue is stopping / the emergency brake fired under the lock.
            aborted = true;
            if (error && error->empty())
                *error = "已停止：扫描结果未加入队列";
            return;
        }
        for (const std::uint64_t id : batchIds) {
            if (id == 0) continue;
            ids.push_back(id);
            ++queuedTotal;
        }
        if (onProgress && queuedTotal > 0) onProgress(queuedTotal);
    };

    // Runs on the WALK's thread (this call's thread). Returning false stops
    // the traversal right away, which is what makes an emergency stop
    // terminate a multi-minute remote scan instead of merely discarding its
    // already-collected result at the end.
    TreeWalkSink sink = [&](const TreeEntry& e) -> bool {
        if (aborted) return false;
        if (rootTemplate.enqueueAbort &&
            rootTemplate.enqueueAbort->load(std::memory_order_relaxed)) {
            aborted = true;
            pending.clear();   // never hand the unflushed tail to the queue
            if (error) *error = "已停止：扫描结果未加入队列";
            return false;
        }
        if (e.isDir) return true;   // parent dirs are made by the file jobs
        TransferRequest req = rootTemplate;
        req.enqueueAbort.reset();   // workers never consult it; avoid N refs
        req.localPath = joinTreePath(rootTemplate.localPath, e.relPath);
        req.remotePath = joinTreePath(rootTemplate.remotePath, e.relPath);
        if (upload) req.ensureRemoteDir = true;
        pending.push_back(std::move(req));
        const auto now = std::chrono::steady_clock::now();
        if (pending.size() >= kBatchFiles ||
            now - lastFlush >= kBatchMaxAge) {
            flush();
        }
        return !aborted;
    };

    if (upload) {
        if (!walkLocalTree(rootTemplate.localPath, sink, &walkErr)) {
            pending.clear();
            if (error) *error = "walk " + rootTemplate.localPath + ": " + walkErr;
            return ids;
        }
    } else if (rootTemplate.protocol == BackendKind::Ftp) {
        FtpSession ftp;
        const FtpResult r = ftp.open(rootTemplate.ftp);
        if (!r.ok()) {
            pending.clear();
            if (error) *error = "ftp open: " + r.message;
            return ids;
        }
        if (!walkRemoteTree(ftp, rootTemplate.remotePath, sink, &walkErr)) {
            pending.clear();
            if (error) *error = "walk " + rootTemplate.remotePath + ": " + walkErr;
            return ids;
        }
    } else {
        const HostKeyPolicy hkPolicy = rootTemplate.trustedHostKeyHex.empty()
            ? HostKeyPolicy::AcceptNew : HostKeyPolicy::Strict;
        SftpSession sftp(hkPolicy);
        std::string acceptedKey;
        const SftpResult r = sftp.open(rootTemplate.ssh,
                                       rootTemplate.trustedHostKeyHex,
                                       &acceptedKey);
        if (!r.ok()) {
            pending.clear();
            if (error) *error = "sftp open: " + r.message;
            return ids;
        }
        if (!walkRemoteTree(sftp, rootTemplate.remotePath, sink, &walkErr)) {
            pending.clear();
            if (error) *error = "walk " + rootTemplate.remotePath + ": " + walkErr;
            return ids;
        }
    }

    if (!aborted) flush();   // tail: fewer than kBatchFiles files left
    return ids;
}

bool TransferQueue::cancel(std::uint64_t jobId) {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& j : all_) {
        if (j->id != jobId) continue;
        if (j->state == TransferState::Queued) j->state = TransferState::Canceled;
        j->ctl.cancel = true;   // running: backend aborts at next chunk
        return true;
    }
    return false;
}

std::size_t TransferQueue::cancelAll() {
    std::size_t stopped = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto it = all_.begin(); it != all_.end();) {
            const TransferState s = (*it)->state.load();
            if (s == TransferState::Queued) {
                // These jobs are dropped below and never reach a worker, so
                // no Finished event is emitted for them. Erase them from the
                // lookup set as well, otherwise a huge canceled batch would
                // stay resident (with credentials) until shutdown().
                (*it)->state = TransferState::Canceled;
                it = all_.erase(it);
                ++stopped;
            } else {
                if (s == TransferState::Running)
                    (*it)->ctl.cancel = true;   // abort at next chunk
                ++it;
            }
        }
        queue_.clear();
        // Emergency stop wipes the UI rows too; do not retain credentials of
        // old terminal jobs that can no longer be retried from the list.
        doneCache_.clear();
        failedCache_.clear();
    }
    cvPop_.notify_all();   // wake parked workers so they observe the empty queue
    cvIdle_.notify_all();
    // A fresh start after the brake should re-create remote parent dirs
    // (the user may have deleted them meanwhile).
    clearRemoteDirCache();
    clearJournal();
    return stopped;
}

std::size_t TransferQueue::pendingJournalCount(std::string* error) const {
    if (!journal_ || !journal_->enabled()) return 0;
    std::vector<JournalRecord> recs;
    std::string err;
    if (!journal_->load(recs, &err)) {
        if (error) *error = err;
        return 0;
    }
    return recs.size();
}

void TransferQueue::clearJournal() {
    if (!journal_ || !journal_->enabled()) return;
    std::lock_guard<std::mutex> lk(journalMu_);
    std::string err;
    journal_->save({}, &err);   // atomic replace: no records survive a restart
}

bool TransferQueue::pause(std::uint64_t jobId) {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& j : all_) {
        if (j->id == jobId) { j->ctl.pause = true; return true; }
    }
    return false;
}

bool TransferQueue::resume(std::uint64_t jobId) {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& j : all_) {
        if (j->id == jobId) { j->ctl.pause = false; return true; }
    }
    return false;
}

bool TransferQueue::setPriority(std::uint64_t jobId, TransferPriority value) {
    TransferEvent changed;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& job : all_) {
            if (job->id != jobId) continue;
            // A worker already owns this job. Changing its priority now
            // cannot affect scheduling and would only make the UI claim an
            // order that does not exist.
            if (job->state.load() != TransferState::Queued) return false;
            if (job->priority == value) return true;
            job->priority = value;
            std::sort(queue_.begin(), queue_.end(),
                      jobComesBefore<std::shared_ptr<Job>>);

            changed.kind = TransferEvent::Kind::PriorityChanged;
            changed.jobId = jobId;
            changed.state = TransferState::Queued;
            changed.mode = job->req.mode;
            changed.priority = value;
            changed.localPath = job->req.localPath;
            changed.remotePath = job->req.remotePath;
            changed.direction = job->req.direction;
            break;
        }
        if (changed.kind != TransferEvent::Kind::PriorityChanged) return false;
    }
    // Wake workers so an idle/paused-resume path observes the new head.
    cvPop_.notify_all();
    emitEvent(changed);
    return true;
}

TransferPriority TransferQueue::priority(std::uint64_t jobId) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& job : all_) {
        if (job->id == jobId) return job->priority;
    }
    return TransferPriority::Medium;
}

bool TransferQueue::isPaused(std::uint64_t jobId) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& j : all_) {
        if (j->id == jobId) return j->ctl.pause;
    }
    return false;
}

void TransferQueue::pauseAll() {
    globalPause_.store(true);
    // Park every running job at its next chunk boundary so the queue halts
    // as one unit (mirrors the per-job pause flag the backends poll).
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& j : all_) j->ctl.pause = true;
}

void TransferQueue::resumeAll() {
    globalPause_.store(false);
    // Un-park jobs; note this clears any per-job pause as well (the global
    // toggle owns the whole queue in FileZilla semantics).
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& j : all_) j->ctl.pause = false;
    cvPop_.notify_all();   // wake workers to resume dequeuing
}

bool TransferQueue::isGloballyPaused() const {
    return globalPause_.load();
}

void TransferQueue::setRateLimit(std::uint64_t bytesPerSec) {
    rateLimit_.store(bytesPerSec);
    // Push the new cap onto every live job so running transfers adjust
    // immediately (backends poll `rate.bytesPerSecLimit` between chunks).
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& j : all_) j->ctl.rate.bytesPerSecLimit = bytesPerSec;
}

void TransferQueue::waitAll() {
    std::unique_lock<std::mutex> lk(mu_);
    // `stopping_` is part of the predicate: once shutdown() has begun the
    // queue is dead and waitAll must not block forever on a job that is
    // being aborted (or on a queue_ that shutdown just cleared).
    cvIdle_.wait(lk, [this] {
        return allIdleLocked() || stopping_.load();
    });
}

void TransferQueue::shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (stopping_.exchange(true)) return;
        for (auto& j : queue_) j->state = TransferState::Canceled;
        for (auto& j : all_) j->ctl.cancel = true;
        queue_.clear();
    }
    cvPop_.notify_all();
    // Clearing the queue can make the pool idle: wake waitAll sleepers so
    // they can observe stopping_ / the empty queue (previously they could
    // sleep forever here).
    cvIdle_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();
    // Workers are gone: close cached control connections now. No progress
    // callback can still be in use after join().
    for (auto& slot : ftpSlots_) slot.session.reset();
    for (auto& slot : sftpSlots_) {
        if (slot.session) slot.session->setProgressCallback(nullptr);
        slot.session.reset();
    }
    // Drop every retained job (and its credentials) at teardown.
    {
        std::lock_guard<std::mutex> lk(mu_);
        all_.clear();
        doneCache_.clear();
        failedCache_.clear();
    }
}

std::size_t TransferQueue::pending() const {
    std::lock_guard<std::mutex> lk(mu_);
    return queue_.size() + running_;
}

unsigned TransferQueue::workerCount() const {
    return workerTarget_.load();
}

void TransferQueue::setWorkers(unsigned n) {
    if (n == 0) n = 1;
    if (n > 64) n = 64;
    const unsigned cur = workerTarget_.load();
    if (n == cur) return;

    if (n < cur) {
        // Shrink: surplus workers finish their current job, then exit. The
        // workers with index >= n are the ones to retire.
        workerTarget_.store(n);
        cvPop_.notify_all();   // wake any idle surplus workers to observe the target
        // Join the retiring workers (index n..cur-1). They are the tail of
        // workers_; join blocks until each has observed the target and left
        // workerLoop (after finishing its in-flight job, if any).
        for (unsigned i = n; i < cur; ++i) {
            if (i < workers_.size() && workers_[i].joinable()) workers_[i].join();
        }
        workers_.erase(workers_.begin() + n, workers_.end());
    } else {
        // Grow: spawn n - cur additional workers.
        workerTarget_.store(n);
        for (unsigned i = cur; i < n; ++i) {
            workers_.emplace_back([this, i] { workerLoop(static_cast<int>(i)); });
        }
    }
}

void TransferQueue::emitEvent(const TransferEvent& ev) {
    EventCallback cb;
    {
        std::lock_guard<std::mutex> lk(mu_);
        cb = onEvent_;
    }
    if (cb) cb(ev);
}

std::shared_ptr<TransferQueue::Job> TransferQueue::popJob(int workerIndex) {
    std::unique_lock<std::mutex> lk(mu_);
    for (;;) {
        cvPop_.wait(lk, [this, workerIndex] {
            return stopping_.load() || (!globalPause_.load() && !queue_.empty()) ||
                   workerIndex >= (int)workerTarget_.load();
        });
        if (stopping_.load()) return nullptr;
        if (workerIndex >= (int)workerTarget_.load()) return nullptr;  // surplus
        if (globalPause_.load()) continue;   // queue halted: wait for resume
        if (!queue_.empty()) {
            auto job = queue_.front();
            queue_.pop_front();
            // The queue shrank outside a RunningGuard (canceled-while-queued
            // jobs never run): wake waitAll here or it can sleep forever.
            if (allIdleLocked()) cvIdle_.notify_all();
            // Canceled jobs return with state == Canceled; the worker emits
            // their terminal event without running them.
            if (job->state.load() != TransferState::Canceled) {
                job->state = TransferState::Running;
                ++running_;
            }
            return job;
        }
    }
}

void TransferQueue::retireJob(std::shared_ptr<Job> job) {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto it = all_.begin(); it != all_.end(); ++it) {
        if (it->get() == job.get()) { all_.erase(it); break; }
    }
    const TransferState s = job->state.load();
    if (s == TransferState::Failed || s == TransferState::Canceled ||
        s == TransferState::Skipped) {
        // Keep terminal failures retryable far beyond the small done cache.
        failedCache_.push_back(std::move(job));
        while (failedCache_.size() > kFailedCache) failedCache_.pop_front();
    } else {
        doneCache_.push_back(std::move(job));
        while (doneCache_.size() > kDoneCache) doneCache_.pop_front();
    }
}

void TransferQueue::workerLoop(int workerIndex) {
    // Close this worker's cached FTP control connection when the worker
    // leaves (pool shrink / shutdown), so idle sessions are not left open
    // on the server.
    struct SlotGuard {
        TransferQueue& q;
        int idx;
        ~SlotGuard() { q.releaseFtpSession(idx); }
    } slotGuard{*this, workerIndex};
    for (;;) {
        std::shared_ptr<Job> job = popJob(workerIndex);
        if (!job) return;

        if (job->state.load() == TransferState::Canceled) {
            // Canceled while queued: emit the terminal event without
            // running (popJob left running_ untouched for this job).
            TransferEvent fe;
            fe.jobId = job->id;
            fe.kind = TransferEvent::Kind::Finished;
            fe.state = TransferState::Canceled;
            fe.localPath = job->req.localPath;
            fe.remotePath = job->req.remotePath;
            fe.direction = job->req.direction;
            emitEvent(fe);
            if (journal_ && journal_->enabled()) {
                std::lock_guard<std::mutex> lk(journalMu_);
                std::string jerr;
                journal_->remove(job->id, &jerr);
            }
            retireJob(std::move(job));
            continue;
        }

        // Decrements running_ and wakes waitAll when this job completes.
        struct RunningGuard {
            TransferQueue& q;
            ~RunningGuard() {
                std::lock_guard<std::mutex> lk(q.mu_);
                --q.running_;
                if (q.allIdleLocked()) q.cvIdle_.notify_all();
            }
        } guard{*this};

        // No exception may escape a worker thread's entry point: that calls
        // std::terminate and kills the whole GUI (the "flash-exit" after a
        // failed download). Convert any escape into a normal failed job.
        auto failWithException = [this, &job](const std::string& msg) {
            TransferEvent fe;
            fe.jobId = job->id;
            fe.kind = TransferEvent::Kind::Finished;
            fe.state = TransferState::Failed;
            fe.error = msg;
            fe.localPath = job->req.localPath;
            fe.remotePath = job->req.remotePath;
            fe.direction = job->req.direction;
            job->state = TransferState::Failed;
            emitEvent(fe);
            if (journal_ && journal_->enabled()) {
                std::lock_guard<std::mutex> lk(journalMu_);
                std::string jerr;
                journal_->remove(job->id, &jerr);
            }
        };
        try {
            runJob(job.get(), workerIndex);
        } catch (const std::exception& ex) {
            failWithException(std::string("传输线程异常: ") + ex.what());
        } catch (...) {
            failWithException("传输线程未知异常");
        }
        // runJob always ends in a terminal state (Done/Failed/Canceled/
        // Skipped) with the Finished event emitted: move the job (and its
        // request credentials) out of the active set.
        retireJob(std::move(job));
    }
}

void TransferQueue::runJob(Job* job, int workerIndex) {
    const TransferRequest& req = job->req;
    TransferEvent ev;
    ev.jobId = job->id;

    // Strict host-key verification when the caller supplied trusted blobs;
    // otherwise trust-on-first-use (AcceptNew), the legacy default.
    const HostKeyPolicy hkPolicy = req.trustedHostKeyHex.empty()
        ? HostKeyPolicy::AcceptNew
        : HostKeyPolicy::Strict;

    // --- pick the pipeline --------------------------------------------------
    TransferMode mode = TransferMode::Store;
    Decision decision;
    if (req.ftzArchive) {
        mode = TransferMode::Ftz1;
    } else if (req.protocol == BackendKind::Sftp &&
               req.direction == TransferDirection::Upload) {
        // A custom SFTP startup command (e.g. sudo ... sftp-server) only
        // applies to the SFTP subsystem/exec-started sftp-server channel,
        // NOT the raw SSH exec compression pipeline. To make elevated
        // writes actually work, force the SFTP Store path when a startup
        // command is configured -- otherwise an auto-Decide "Compress"
        // verdict would upload through an unprivileged exec channel.
        if (!req.ssh.sftpCommand.empty()) {
            mode = TransferMode::Store;
        } else if (req.autoDecide) {
            const FileProbe probe = probeLocalFile(req.localPath);
            decision = decideFullFunnel(probe, req.costModel);
            mode = decision.verdict == Verdict::Compress
                ? TransferMode::Compress
                : TransferMode::Store;
        } else {
            mode = req.mode;
        }
    }

    // The Compress pipeline is a raw SSH exec channel running a remote
    // decompressor (`zstd -d -c - -o {file}` by default). A minimal Linux
    // host without the zstd package answers exit 127 "command not found"
    // AFTER the whole file has been compressed and streamed, so auto-Decide
    // would otherwise guarantee a failure there. Probe once per host and
    // fall back to ordinary SFTP, which needs nothing on the remote but the
    // sftp subsystem. A caller-supplied template is an explicit choice and
    // is never second-guessed.
    // Only open a probe exec channel when the default agent would actually
    // be used: downloads, Store/Ftz1 jobs and custom templates must not pay
    // an extra SSH round trip per job.
    bool hostHasZstd = true;
    if (mode == TransferMode::Compress && req.pushCommandTemplate.empty()) {
        hostHasZstd = remoteHasZstd(req.ssh, req.trustedHostKeyHex, hkPolicy);
    }
    if (compressNeedsStoreFallback(mode, !req.pushCommandTemplate.empty(),
                                   hostHasZstd)) {
        mode = TransferMode::Store;
        ev.note = "远端未安装 zstd，已自动改用普通 SFTP 直传";
    }

    ev.kind = TransferEvent::Kind::Started;
    ev.mode = mode;
    ev.priority = job->priority;
    ev.decision = decision;
    ev.state = TransferState::Running;
    ev.localPath = req.localPath;
    ev.remotePath = req.remotePath;
    ev.direction = req.direction;
    emitEvent(ev);

    // Directory archive is its own pipeline (pack -> transfer -> extract);
    // it emits its own progress and terminal events and returns early.
    if (req.dirArchive) {
        runDirArchiveJob(job, ev, workerIndex);
        return;
    }

    // ---- same-name conflict detection (plain files only) ------------------
    // Overwrite (default) and Ftz1 containers skip this entirely (zero cost).
    // Skip/Smart use the worker's CACHED session. Opening a short-lived
    // connection per file only to stat the target doubled the handshake
    // count on every batch and triggered sshd MaxStartups throttling.
    if (req.conflict != ConflictPolicy::Overwrite &&
        mode != TransferMode::Ftz1) {
        FtpSession* conflictFtp = nullptr;
        SftpSession* conflictSftp = nullptr;
        if (req.protocol == BackendKind::Ftp) {
            const FtpResult cr =
                ftpSessionFor(workerIndex, req.ftp, &conflictFtp);
            if (!cr.ok()) conflictFtp = nullptr;   // proceed conservatively
        } else {
            // No retry here: the transfer stage below opens with its full
            // backoff + UI "retrying" note. A single attempt is enough to
            // decide whether a cached session is available for the check.
            const SftpResult cr = sftpSessionFor(
                workerIndex, req.ssh, req.trustedHostKeyHex, hkPolicy,
                &job->ctl, 1, nullptr, &conflictSftp);
            if (!cr.ok()) conflictSftp = nullptr;
        }

        RemoteStat src, dst;
        if (req.direction == TransferDirection::Upload) {
            src = localStat(req.localPath);
            dst = remoteStatFor(req, conflictFtp, conflictSftp);
        } else {
            src = remoteStatFor(req, conflictFtp, conflictSftp);
            dst = localStat(req.localPath);
        }
        bool skip = false;
        if (req.conflict == ConflictPolicy::Skip) {
            skip = dst.exists;
        } else {   // Smart: prove the bytes are identical, ignore timestamps
            bool contentMatches = false;
            if (dst.exists && !dst.isDir && src.size == dst.size) {
                if (src.size == 0) {
                    // Two empty files are byte-identical by definition; do
                    // not burn a RETR/sftp_open on every .gitkeep placeholder.
                    contentMatches = true;
                } else if (conflictFtp) {
                    FtpResult cr = conflictFtp->contentEquals(
                        req.remotePath, req.localPath, &contentMatches,
                        &job->ctl);
                    if (!cr.ok()) contentMatches = false;
                } else if (conflictSftp) {
                    SftpResult cr = conflictSftp->contentEquals(
                        req.remotePath, req.localPath, &contentMatches,
                        &job->ctl);
                    if (!cr.ok()) contentMatches = false;
                }
            }
            // A comparison that could not be performed never proves equality,
            // so the file is overwritten rather than silently skipped.
            skip = smartShouldSkip(src, dst, contentMatches);
        }
        if (skip) {
            TransferEvent se;
            se.jobId = job->id;
            se.kind = TransferEvent::Kind::Finished;
            se.state = TransferState::Skipped;
            se.mode = mode;
            se.localPath = req.localPath;
            se.remotePath = req.remotePath;
            se.direction = req.direction;
            se.error = req.conflict == ConflictPolicy::Smart
                ? "目标文件内容完全相同，已跳过（智能）"
                : "目标已存在，已跳过";
            job->state = TransferState::Skipped;
            emitEvent(se);
            if (journal_ && journal_->enabled()) {
                std::lock_guard<std::mutex> lk(journalMu_);
                std::string jerr;
                journal_->remove(job->id, &jerr);
            }
            return;
        }
    }

    ProgressGate gate(progressMinIntervalMs_);
    TransferProgress tp;
    tp.compressionRatio = 1.0;

    // Downloads always materialize the local parent chain (recursive
    // downloads land in trees that may not exist yet).
    if (req.direction == TransferDirection::Download)
        ensureLocalParentDir(req.localPath);

    // A same-named FOLDER at the destination cannot be opened with "wb".
    // Without this check the backend fails with an opaque "cannot open
    // local ..." and the user is left staring at a folder where the file
    // should be (the "xxx.conf downloaded as a folder" report).
    if (req.direction == TransferDirection::Download &&
        localPathIsDirectory(req.localPath)) {
        TransferEvent se;
        se.jobId = job->id;
        se.kind = TransferEvent::Kind::Finished;
        se.state = TransferState::Failed;
        se.mode = mode;
        se.localPath = req.localPath;
        se.remotePath = req.remotePath;
        se.direction = req.direction;
        se.error = "目标已是同名文件夹，无法写入文件；请删除或改名后重试：" +
                   req.localPath;
        job->state = TransferState::Failed;
        emitEvent(se);
        if (journal_ && journal_->enabled()) {
            std::lock_guard<std::mutex> lk(journalMu_);
            std::string jerr;
            journal_->remove(job->id, &jerr);
        }
        return;
    }

    auto emitProgress = [&](bool force = false) {
        if (!gate.pass(force)) return;
        tp.speedBytesPerSec = tp.bytesMoved > 0
            ? (double)tp.bytesMoved / gate.intervalSeconds()
            : 0.0;
        TransferEvent pe;
        pe.jobId = job->id;
        pe.kind = TransferEvent::Kind::Progress;
        pe.state = TransferState::Running;
        pe.mode = mode;
        pe.progress = tp;
        emitEvent(pe);
    };

    std::string error;
    TransferState finalState = TransferState::Done;
    // Already-transferred prefix picked up by resume mode. Backends count
    // progress differently (curl includes the prefix, SFTP does not), so
    // mapProgress normalizes to "moved counts the prefix exactly once".
    std::uint64_t resumePrefix = 0;
    auto mapProgress = [&](std::uint64_t moved, std::uint64_t total) {
        if (moved >= resumePrefix) {
            tp.bytesMoved = moved;
            tp.bytesTotal = total;
        } else {
            tp.bytesMoved = resumePrefix + moved;
            tp.bytesTotal = resumePrefix + total;
        }
        // If the backend could not learn the remote size (total == 0), keep
        // the bar alive by treating the moved bytes as a floor. The percent
        // is then approximate, but the user sees forward progress instead of
        // a frozen 0% / empty speed field.
        if (tp.bytesTotal == 0 && tp.bytesMoved > 0)
            tp.bytesTotal = tp.bytesMoved;
        tp.bytesOnWire = tp.bytesMoved;
        tp.compressionRatio = 1.0;
        emitProgress();
    };

    // A transient SSH/SFTP failure must not look like a frozen queue. Emit
    // a Running progress event with a short human-readable note before each
    // backoff; the GUI already renders `TransferEvent::note` on the row.
    auto emitRetryNote = [&](const std::string& what, int attempt,
                             int maxRetries) {
        TransferEvent pe;
        pe.jobId = job->id;
        pe.kind = TransferEvent::Kind::Progress;
        pe.state = TransferState::Running;
        pe.mode = mode;
        pe.progress = tp;
        pe.localPath = req.localPath;
        pe.remotePath = req.remotePath;
        pe.direction = req.direction;
        pe.note = what + "，正在重试 (" +
                  std::to_string(attempt + 1) + "/" +
                  std::to_string(maxRetries) + ")…";
        emitEvent(pe);
    };

    if (mode == TransferMode::Ftz1 && req.protocol == BackendKind::Ftp) {
        error = "ftz archive requires an sftp/ssh endpoint";
        finalState = TransferState::Failed;
    } else if (mode == TransferMode::Ftz1) {
        // ---- FTZ1 container pipeline (SFTP endpoints, both ways) --------
        // Reuse the worker's authenticated session instead of performing a
        // fresh SSH handshake for every container.
        SftpSession* sftp = nullptr;
        auto openRetry = [&](int attempt, int maxRetries) {
            emitRetryNote("SSH/SFTP 连接失败", attempt, maxRetries);
        };
        SftpResult r = sftpSessionFor(workerIndex, req.ssh,
                                      req.trustedHostKeyHex, hkPolicy,
                                      &job->ctl, 3, openRetry, &sftp);
        if (!r.ok()) {
            error = std::string("sftp open: ") + r.message;
            finalState = r.status == SftpStatus::Canceled
                ? TransferState::Canceled : TransferState::Failed;
        } else {
            SftpProgressScope progressScope{sftp};
            if (req.direction == TransferDirection::Upload) {
                // local -> container -> remotePath + ".ftz1"
                const std::string container = req.localPath + ".ftz1.part";
                FtzInfo info;
                const FtzStatus fs = ftzWrite(req.localPath, container, 8,
                                              req.zstdLevel, &info);
                if (fs != FtzStatus::Ok) {
                    error = std::string("ftzWrite: ") + ftzStatusName(fs);
                    finalState = TransferState::Failed;
                } else {
                    const std::uint64_t containerSize = localFileSize(container);
                    tp.compressionRatio = info.originalSize > 0
                        ? (double)containerSize / (double)info.originalSize
                        : 1.0;
                    sftp->setProgressCallback(
                        [&](std::uint64_t moved, std::uint64_t total) {
                            tp.bytesMoved = moved;
                            tp.bytesTotal = total;
                            tp.bytesOnWire = moved;
                            emitProgress();
                        });
                    std::uint64_t moved = 0;
                    SftpResult tr = sftp->upload(container,
                        req.remotePath + ".ftz1", 0, &moved, &job->ctl);
                    std::remove(container.c_str());
                    if (tr.status == SftpStatus::Canceled) {
                        finalState = TransferState::Canceled;
                    } else if (!tr.ok()) {
                        error = tr.message;
                        finalState = TransferState::Failed;
                        if (isTransientSftpError(tr)) {
                            progressScope.reset();
                            releaseSftpSession(workerIndex);
                        }
                    } else {
                        tp.bytesMoved = tp.bytesTotal = containerSize;
                        tp.bytesOnWire = containerSize;
                    }
                }
            } else {
                // remotePath is the container; localPath the extraction target.
                const std::string container = req.localPath + ".ftz1.part";
                sftp->setProgressCallback(
                    [&](std::uint64_t moved, std::uint64_t total) {
                        tp.bytesMoved = moved;
                        tp.bytesTotal = total;
                        tp.bytesOnWire = moved;
                        emitProgress();
                    });
                std::uint64_t moved = 0;
                SftpResult tr = sftp->download(req.remotePath, container, 0,
                                               &moved, &job->ctl);
                if (tr.status == SftpStatus::Canceled) {
                    finalState = TransferState::Canceled;
                    std::remove(container.c_str());
                } else if (!tr.ok()) {
                    error = tr.message;
                    finalState = TransferState::Failed;
                    std::remove(container.c_str());
                    if (isTransientSftpError(tr)) {
                        progressScope.reset();
                        releaseSftpSession(workerIndex);
                    }
                } else {
                    // Frame-level hash verification; corrupt frames are named.
                    std::vector<std::uint32_t> bad;
                    const FtzStatus fs = ftzExtract(container, req.localPath, &bad);
                    std::remove(container.c_str());
                    if (fs != FtzStatus::Ok) {
                        error = std::string("ftzExtract: ") + ftzStatusName(fs);
                        if (!bad.empty()) {
                            error += " (bad frames";
                            for (std::uint32_t f : bad)
                                error += " " + std::to_string(f);
                            error += ")";
                        }
                        finalState = TransferState::Failed;
                    } else {
                        tp.bytesMoved = tp.bytesTotal = moved;
                        tp.bytesOnWire = moved;
                    }
                }
            }
        }
    } else if (req.protocol == BackendKind::Ftp) {
        // Shared-hosting FTP servers cap concurrent connections per IP and
        // throttle rapid logins. The old code opened a NEW connection
        // (TCP + USER/PASS + PWD) for EVERY file, so a 3,000-file upload
        // looked like a connection flood and produced exactly the two log
        // lines we saw: "connect/auth check (PWD): Connection timed out
        // after 10001 ms" and "upload: Timeout was reached".
        //
        // Now: one long-lived control connection per worker, remote parent
        // dirs created only once, and a transient timeout retried with
        // backoff on a FRESH connection (a half-dead socket must never be
        // reused).
        constexpr int kMaxFtpAttempts = 3;
        const std::string scope = remoteDirScope(req);
        int attemptsMade = 0;
        auto retryFtp = [&](int attempt, bool truncated = false) -> bool {
            TransferEvent pe;
            pe.jobId = job->id;
            pe.kind = TransferEvent::Kind::Progress;
            pe.state = TransferState::Running;
            pe.mode = mode;
            pe.progress = tp;
            // A truncated transfer usually means the server dropped a data
            // connection (concurrency cap / throttling). Give it longer to
            // recover than a plain connect timeout.
            pe.note = (truncated ? "传输被中断（不完整），正在重试 ("
                                 : "连接/传输超时，正在重试 (") +
                      std::to_string(attempt + 1) + "/" +
                      std::to_string(kMaxFtpAttempts - 1) + ")…";
            pe.localPath = req.localPath;
            pe.remotePath = req.remotePath;
            pe.direction = req.direction;
            emitEvent(pe);
            // 600/1500 ms for timeouts; 1200/3000 ms for truncated data so
            // a busy shared host can drain its pending connections.
            const int base = truncated ? 1200 : 600;
            const int step = truncated ? 1800 : 900;
            return waitRetryMs(base + attempt * step, stopping_, job->ctl);
        };

        for (int attempt = 0; attempt < kMaxFtpAttempts; ++attempt) {
            attemptsMade = attempt + 1;
            if (stopping_.load(std::memory_order_relaxed) ||
                job->ctl.cancel.load(std::memory_order_relaxed)) {
                finalState = TransferState::Canceled;
                break;
            }

            FtpOptions opt = req.ftp;
            // Give a congested server progressively more time to answer
            // the handshake on retries (10 s -> 15 s -> 20 s).
            opt.connectTimeoutMs = req.ftp.connectTimeoutMs + attempt * 5000;
            FtpSession* ftp = nullptr;
            const FtpResult openRes = ftpSessionFor(workerIndex, opt, &ftp);
            if (!openRes.ok()) {
                error = std::string("ftp open: ") + openRes.message;
                if (isTransientFtpError(openRes) &&
                    attempt + 1 < kMaxFtpAttempts) {
                    releaseFtpSession(workerIndex);
                    if (retryFtp(attempt)) continue;
                    finalState = TransferState::Canceled;
                    break;
                }
                finalState = TransferState::Failed;
                break;
            }

            if (req.direction == TransferDirection::Upload &&
                req.ensureRemoteDir) {
                ensureRemoteDirFtp(*ftp, req.remotePath, scope,
                                   remoteDirMu_, remoteDirsReady_);
            }
            resumePrefix = 0;
            if (req.resume) {
                if (req.direction == TransferDirection::Upload) {
                    std::uint64_t remoteSize = 0;
                    if (ftp->size(req.remotePath, &remoteSize).ok())
                        resumePrefix = remoteSize;
                } else {
                    resumePrefix = localFileSize(req.localPath);
                }
            }
            ftp->setProgressCallback(
                [&](std::uint64_t moved, std::uint64_t total) {
                    mapProgress(moved, total);
                });
            std::uint64_t moved = 0;
            const FtpResult tr =
                req.direction == TransferDirection::Upload
                    ? ftp->upload(req.localPath, req.remotePath, resumePrefix,
                                  &moved, &job->ctl)
                    : ftp->download(req.remotePath, req.localPath,
                                    resumePrefix, &moved, &job->ctl);
            // The session outlives this job now: never leave a callback
            // capturing this stack frame (mapProgress / tp / job) behind.
            ftp->setProgressCallback(nullptr);
            if (tr.status == FtpStatus::Canceled) {
                finalState = TransferState::Canceled;
                break;
            }
            if (!tr.ok()) {
                error = tr.message;
                const bool truncated = tr.curlCode == 18 /* CURLE_PARTIAL_FILE */;
                if (isTransientFtpError(tr) &&
                    attempt + 1 < kMaxFtpAttempts) {
                    // FtpSession::download() already deletes a truncated
                    // local file; clear it here too so a retry can never
                    // append to a broken prefix (and so a failed job does
                    // not leave a fake "downloaded" file on disk).
                    if (req.direction == TransferDirection::Download && truncated)
                        removeLocalFileUtf8(req.localPath);
                    // A half-dead control connection must not be reused.
                    releaseFtpSession(workerIndex);
                    if (retryFtp(attempt, truncated)) continue;
                    finalState = TransferState::Canceled;
                    break;
                }
                finalState = TransferState::Failed;
                break;
            }
            tp.bytesMoved = resumePrefix + moved;
            tp.bytesTotal = std::max(tp.bytesTotal, tp.bytesMoved);
            tp.bytesOnWire = tp.bytesMoved;
            finalState = TransferState::Done;
            break;
        }
        if (finalState == TransferState::Failed && attemptsMade > 1)
            error += "（已自动重试 " + std::to_string(attemptsMade - 1) +
                     " 次仍失败）";
        // A truncated transfer that survived all retries is almost always
        // the server cutting concurrent PASV data connections. Tell the
        // user what to change instead of leaving an opaque curl string.
        if (finalState == TransferState::Failed) {
            std::string low = error;
            for (char& c : low)
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (low.find("partial file") != std::string::npos)
                error += "；服务器可能限制了并发连接数，请调小「并发数」（例如 2 或 1）后重试";
        }
    } else if (mode == TransferMode::Store) {
        // One authenticated SFTP session per worker, reused across files.
        // A fresh handshake per file was the direct cause of
        // "sftp open: handshake: Failed getting banner" on hosts whose sshd
        // MaxStartups/login throttling rejects connection bursts. The global
        // handshake lease in ssh_exec.cpp also covers the GUI's own session.
        constexpr int kMaxSftpAttempts = 3;
        int attemptsMade = 0;
        for (int attempt = 0; attempt < kMaxSftpAttempts; ++attempt) {
            attemptsMade = attempt + 1;
            if (stopping_.load(std::memory_order_relaxed) ||
                job->ctl.cancel.load(std::memory_order_relaxed)) {
                finalState = TransferState::Canceled;
                break;
            }

            SftpSession* sftp = nullptr;
            const SftpResult openRes = sftpSessionFor(
                workerIndex, req.ssh, req.trustedHostKeyHex, hkPolicy,
                &job->ctl, 1, {}, &sftp);
            if (!openRes.ok()) {
                error = std::string("sftp open: ") + openRes.message;
                if (isTransientSftpError(openRes) &&
                    attempt + 1 < kMaxSftpAttempts) {
                    releaseSftpSession(workerIndex);
                    emitRetryNote("SSH/SFTP 握手失败", attempt,
                                  kMaxSftpAttempts - 1);
                    // Longer than FTP's backoff: sshd throttling needs time
                    // to drain unauthenticated connection slots.
                    if (waitRetryMs(1200 + attempt * 1800, stopping_,
                                    job->ctl)) continue;
                    finalState = TransferState::Canceled;
                    break;
                }
                finalState = openRes.status == SftpStatus::Canceled
                    ? TransferState::Canceled : TransferState::Failed;
                break;
            }

            SftpProgressScope progressScope{sftp};
            if (req.direction == TransferDirection::Upload &&
                req.ensureRemoteDir) {
                ensureRemoteDirSftp(*sftp, req.remotePath,
                                    remoteDirScope(req), remoteDirMu_,
                                    remoteDirsReady_);
            }
            resumePrefix = 0;
            if (req.resume) {
                if (req.direction == TransferDirection::Upload) {
                    std::uint64_t remoteSize = 0;
                    if (sftp->size(req.remotePath, &remoteSize).ok())
                        resumePrefix = remoteSize;
                } else {
                    resumePrefix = localFileSize(req.localPath);
                }
            }
            sftp->setProgressCallback(
                [&](std::uint64_t moved, std::uint64_t total) {
                    mapProgress(moved, total);
                });
            std::uint64_t moved = 0;
            SftpResult tr = req.direction == TransferDirection::Upload
                ? sftp->upload(req.localPath, req.remotePath, resumePrefix,
                               &moved, &job->ctl)
                : sftp->download(req.remotePath, req.localPath, resumePrefix,
                                 &moved, &job->ctl);
            progressScope.reset();   // cached session must not retain closure
            if (tr.status == SftpStatus::Canceled) {
                finalState = TransferState::Canceled;
                break;
            }
            if (!tr.ok()) {
                error = tr.message;
                if (isTransientSftpError(tr) &&
                    attempt + 1 < kMaxSftpAttempts) {
                    // A dropped session must never be reused, and a partial
                    // local download must not be appended to on the retry.
                    if (req.direction == TransferDirection::Download)
                        removeLocalFileUtf8(req.localPath);
                    releaseSftpSession(workerIndex);
                    emitRetryNote("传输中断", attempt,
                                  kMaxSftpAttempts - 1);
                    if (waitRetryMs(1200 + attempt * 1800, stopping_,
                                    job->ctl)) continue;
                    finalState = TransferState::Canceled;
                    break;
                }
                finalState = TransferState::Failed;
                break;
            }
            tp.bytesMoved = resumePrefix + moved;
            tp.bytesTotal = std::max(tp.bytesTotal, tp.bytesMoved);
            tp.bytesOnWire = tp.bytesMoved;
            finalState = TransferState::Done;
            break;
        }
        if (finalState == TransferState::Failed && attemptsMade > 1)
            error += "（已自动重试 " + std::to_string(attemptsMade - 1) +
                     " 次仍失败）";
    } else {
        // Compress: one exec channel per job, streaming zstd. Resume stats
        // the remote partial through the worker's cached SFTP session.
        const std::uint64_t localSize = localFileSize(req.localPath);
        std::uint64_t resumeFrom = 0;
        bool alreadyComplete = false;

        SftpSession* helper = nullptr;
        if (req.direction == TransferDirection::Upload &&
            (req.ensureRemoteDir || req.resume)) {
            auto helperRetry = [&](int attempt, int maxRetries) {
                emitRetryNote("SSH/SFTP 连接失败", attempt, maxRetries);
            };
            const SftpResult hr = sftpSessionFor(
                workerIndex, req.ssh, req.trustedHostKeyHex, hkPolicy,
                &job->ctl, 3, helperRetry, &helper);
            if (hr.ok()) {
                if (req.ensureRemoteDir)
                    ensureRemoteDirSftp(*helper, req.remotePath,
                                        remoteDirScope(req), remoteDirMu_,
                                        remoteDirsReady_);
                if (req.resume) {
                    std::uint64_t remoteSize = 0;
                    if (helper->size(req.remotePath, &remoteSize).ok()) {
                        if (remoteSize == localSize) {
                            alreadyComplete = true;
                        } else if (remoteSize < localSize) {
                            resumeFrom = remoteSize;
                        } else {
                            // Remote longer than local (stale file): restart
                            // from scratch so the -o template can truncate.
                            helper->removeFile(req.remotePath);
                        }
                    }
                }
            } else {
                helper = nullptr;
            }
        }
        if (alreadyComplete) {
            // Nothing to ship: the remote already holds the exact file.
            tp.bytesMoved = tp.bytesTotal = localSize;
            TransferEvent fe;
            fe.jobId = job->id;
            fe.kind = TransferEvent::Kind::Finished;
            fe.state = TransferState::Done;
            fe.mode = mode;
            fe.progress = tp;
            fe.localPath = req.localPath;
            fe.remotePath = req.remotePath;
            fe.direction = req.direction;
            job->state = TransferState::Done;
            emitEvent(fe);
            return;
        }

        // An exec channel is one-shot, so this path cannot reuse a session,
        // but the global handshake lease paces its connections. Transient
        // banner/drop failures are retried with an interruptible backoff.
        constexpr int kMaxExecAttempts = 3;
        int attemptsMade = 0;
        for (int attempt = 0; attempt < kMaxExecAttempts; ++attempt) {
            attemptsMade = attempt + 1;
            if (stopping_.load(std::memory_order_relaxed) ||
                job->ctl.cancel.load(std::memory_order_relaxed)) {
                finalState = TransferState::Canceled;
                break;
            }
            SshExec ssh(hkPolicy);
            std::string acceptedKey;
            SshResult r = ssh.open(req.ssh,
                buildPushCommand(req, resumeFrom > 0),
                req.trustedHostKeyHex, &acceptedKey);
            if (!r.ok()) {
                error = std::string("ssh open: ") + r.message;
                if (isTransientSshError(r) &&
                    attempt + 1 < kMaxExecAttempts) {
                    emitRetryNote("SSH 连接失败", attempt,
                                  kMaxExecAttempts - 1);
                    if (waitRetryMs(1200 + attempt * 1800, stopping_,
                                    job->ctl)) continue;
                    finalState = TransferState::Canceled;
                    break;
                }
                finalState = r.status == SshStatus::Canceled
                    ? TransferState::Canceled : TransferState::Failed;
                break;
            }

            SshPushOptions opts;
            opts.zstdLevel = req.zstdLevel;
            opts.control = &job->ctl;
            opts.resumeFrom = resumeFrom;
            resumePrefix = resumeFrom;
            SshPushStats st;
            opts.onProgress = [&](const SshPushStats& s) {
                tp.bytesMoved = resumePrefix + s.localBytes;
                tp.bytesOnWire = s.compressedBytes;
                tp.bytesTotal = localSize;
                tp.compressionRatio = s.localBytes > 0
                    ? (double)s.compressedBytes / (double)s.localBytes
                    : 1.0;
                emitProgress();
            };
            SshResult pr = sshPushFile(ssh, req.localPath, opts, &st);
            if (pr.status == SshStatus::Canceled) {
                finalState = TransferState::Canceled;
                break;
            }
            if (!pr.ok()) {
                error = pr.message;
                if (isTransientSshError(pr) &&
                    attempt + 1 < kMaxExecAttempts) {
                    // Re-stat the remote partial before appending again.
                    if (req.resume && helper && helper->isOpen()) {
                        std::uint64_t remoteSize = 0;
                        if (helper->size(req.remotePath, &remoteSize).ok()) {
                            if (remoteSize == localSize) {
                                tp.bytesMoved = tp.bytesTotal = localSize;
                                finalState = TransferState::Done;
                                break;
                            }
                            if (remoteSize < localSize) resumeFrom = remoteSize;
                            else {
                                helper->removeFile(req.remotePath);
                                resumeFrom = 0;
                            }
                        }
                    }
                    emitRetryNote("传输中断", attempt,
                                  kMaxExecAttempts - 1);
                    if (waitRetryMs(1200 + attempt * 1800, stopping_,
                                    job->ctl)) continue;
                    finalState = TransferState::Canceled;
                    break;
                }
                finalState = TransferState::Failed;
                break;
            }
            tp.bytesMoved = resumePrefix + st.localBytes;
            tp.bytesTotal = localSize;
            tp.bytesOnWire = st.compressedBytes;
            tp.compressionRatio = st.localBytes > 0
                ? (double)st.compressedBytes / (double)st.localBytes
                : 1.0;
            // 0-byte-drift check: the remote file must now be exactly
            // localSize bytes (upload direction only).
            if (req.direction == TransferDirection::Upload) {
                SftpSession* verify = helper;
                if (!verify) {
                    sftpSessionFor(workerIndex, req.ssh,
                                   req.trustedHostKeyHex, hkPolicy,
                                   &job->ctl, 3, {}, &verify);
                }
                std::uint64_t remoteSize = 0;
                if (verify && verify->isOpen() &&
                    verify->size(req.remotePath, &remoteSize).ok() &&
                    remoteSize != localSize) {
                    error = "size mismatch after push: remote " +
                            std::to_string(remoteSize) + " vs local " +
                            std::to_string(localSize);
                    finalState = TransferState::Failed;
                }
            }
            break;
        }
        if (finalState == TransferState::Failed && attemptsMade > 1)
            error += "（已自动重试 " + std::to_string(attemptsMade - 1) +
                     " 次仍失败）";
    }

    if (finalState == TransferState::Failed) {
        const std::string low = asciiLower(error);
        if (low.find("check --sftp-cmd") == std::string::npos &&
            (low.find("failed getting banner") != std::string::npos ||
             low.find("ssh banner") != std::string::npos ||
             low.find("handshake") != std::string::npos ||
             low.find("status message") != std::string::npos)) {
            error += "；远端 SSH 可能限制了并发连接，请把「并发数」调到 1 后重试，"
                     "并检查 sshd MaxStartups 或 fail2ban 是否拦截了客户端";
        }
    }

    // Final event: always forced so the last sample is not swallowed by
    // the throttle.
    TransferEvent fe;
    fe.jobId = job->id;
    fe.kind = TransferEvent::Kind::Finished;
    fe.state = finalState;
    fe.mode = mode;
    fe.progress = tp;
    fe.error = error;
    fe.localPath = req.localPath;
    fe.remotePath = req.remotePath;
    fe.direction = req.direction;
    job->state = finalState;
    emitEvent(fe);

    // Trim the journal: a terminal job is no longer resumable.
    if (journal_ && journal_->enabled()) {
        std::lock_guard<std::mutex> lk(journalMu_);
        std::string jerr;
        journal_->remove(job->id, &jerr);
    }
}

// ---- directory archive pipeline -------------------------------------------

namespace {

// Quotes a path for a remote shell command. See shell_quote.hpp: single-quote
// POSIX scheme; neutralizes $, `, \, ", ! -- the old double-quote scheme
// opened all of those to command substitution in filenames.
inline std::string shQuote(const std::string& s) { return shellQuote(s); }

// Runs one remote shell command over a fresh SSH exec channel and returns
// true on exit status 0. Used for the remote tar/zstd extract/pack steps of
// a directory-archive transfer.
bool runRemoteCommand(const SshEndpoint& ep, const std::string& command,
                      const std::vector<std::string>& trusted,
                      const HostKeyPolicy hkPolicy, std::string* errOut) {
    SshExec ssh(hkPolicy);
    std::string accepted;
    SshResult r = ssh.open(ep, command, trusted, &accepted);
    if (!r.ok()) {
        if (errOut) *errOut = "ssh open: " + r.message;
        return false;
    }
    // Send EOF so a command that reads stdin (e.g. `tar`) won't hang.
    ssh.sendEof();
    std::string stderrTail;
    ssh.setStderrSink([&](const void* p, std::size_t n) {
        stderrTail.append(static_cast<const char*>(p), n);
        if (stderrTail.size() > 512) stderrTail = stderrTail.substr(stderrTail.size() - 512);
    });
    while (ssh.pump(500)) {}
    const int code = ssh.exitCode();
    ssh.close();
    if (code != 0) {
        if (errOut) *errOut = "remote command exited " + std::to_string(code) +
                              (stderrTail.empty() ? "" : ": " + stderrTail);
        return false;
    }
    return true;
}

// The exec-channel Compress pipeline runs `zstd -d -c - -o {file}` on the
// remote host. Minimal AlmaLinux/CentOS/RHEL images ship without the zstd
// package, so bash answers 127 "zstd: command not found" only AFTER the
// whole local file has been compressed and streamed. Probe once per host
// (cached for the process lifetime); runJob() uses the answer to downgrade
// such jobs to plain SFTP before sending a single byte.
bool remoteHasZstd(const SshEndpoint& ep,
                   const std::vector<std::string>& trusted,
                   HostKeyPolicy hkPolicy) {
    static std::mutex cacheMu;
    static std::map<std::string, bool> cache;
    const std::string key = ep.host + ":" + std::to_string(ep.port) + "@" + ep.user;
    {
        std::lock_guard<std::mutex> lk(cacheMu);
        const auto it = cache.find(key);
        if (it != cache.end()) return it->second;
    }
    const std::string probe = "command -v zstd >/dev/null 2>&1";
    std::string probeErr;
    const bool ok = runRemoteCommand(ep, probe, trusted, hkPolicy, &probeErr);
    std::lock_guard<std::mutex> lk(cacheMu);
    cache[key] = ok;
    return ok;
}

// A directory upload/download can only use `tar --zstd` when the remote
// actually has the zstd executable. Minimal AlmaLinux/CentOS installs
// usually do NOT, and GNU tar then dies with "zstd: Cannot exec". Probe
// once per host (cached for the process lifetime) and fall back to a plain
// .tar archive, which any POSIX tar can unpack.
bool remoteSupportsZstd(const SshEndpoint& ep,
                        const std::vector<std::string>& trusted,
                        HostKeyPolicy hkPolicy) {
    static std::mutex cacheMu;
    static std::map<std::string, bool> cache;
    const std::string key = ep.host + ":" + std::to_string(ep.port) + "@" + ep.user;
    {
        std::lock_guard<std::mutex> lk(cacheMu);
        const auto it = cache.find(key);
        if (it != cache.end()) return it->second;
    }
    const std::string probe =
        "command -v zstd >/dev/null 2>&1 && tar --help 2>&1 | grep -q -- '--zstd'";
    std::string probeErr;
    const bool ok = runRemoteCommand(ep, probe, trusted, hkPolicy, &probeErr);
    std::lock_guard<std::mutex> lk(cacheMu);
    cache[key] = ok;
    return ok;
}

}  // namespace

void TransferQueue::runDirArchiveJob(Job* job, const TransferEvent& started,
                                     int workerIndex) {
    const TransferRequest& req = job->req;
    const HostKeyPolicy hkPolicy = req.trustedHostKeyHex.empty()
        ? HostKeyPolicy::AcceptNew : HostKeyPolicy::Strict;
    ProgressGate gate(progressMinIntervalMs_);
    TransferProgress tp;
    tp.compressionRatio = 1.0;

    auto emitProgress = [&](std::uint64_t moved, std::uint64_t total,
                            bool force = false) {
        if (!gate.pass(force)) return;
        tp.bytesMoved = moved;
        tp.bytesTotal = total;
        tp.bytesOnWire = moved;
        TransferEvent pe;
        pe.jobId = job->id;
        pe.kind = TransferEvent::Kind::Progress;
        pe.state = TransferState::Running;
        pe.mode = TransferMode::Ftz1;   // archive path reports as Ftz1-like
        pe.progress = tp;
        emitEvent(pe);
    };

    std::string error;
    TransferState finalState = TransferState::Done;

    // Pack/extract happens on the side that can run code. Upload: pack here.
    // Download: the remote (SFTP) packs via exec; we extract here.
    const bool isUpload = req.direction == TransferDirection::Upload;
    const bool sftp = req.protocol == BackendKind::Sftp;
    // `tar --zstd` also needs the zstd binary on the remote. Minimal Linux
    // images often omit it; in that case use a plain .tar that any POSIX tar
    // can unpack. The probe runs once per host and is cached.
    const bool useZstd = sftp && remoteSupportsZstd(req.ssh,
                                                    req.trustedHostKeyHex,
                                                    hkPolicy);
    const std::string archiveExt = useZstd ? ".tar.zst" : ".tar";

    if (isUpload) {
        // --- pack locally ------------------------------------------------
        const std::string tmp = req.localPath + ".dirarchive.tmp";
        emitProgress(0, 0);
        const DirArchiveStatus as = archiveDirectory(req.localPath, tmp,
                                                     req.zstdLevel, useZstd);
        if (as != DirArchiveStatus::Ok) {
            error = std::string("打包失败: ") + dirArchiveStatusName(as);
            finalState = TransferState::Failed;
        } else {
            const std::string remoteArchive = req.remotePath + archiveExt;
            std::uint64_t moved = 0;
            // Reuse the worker's authenticated SFTP session for mkdir,
            // upload and cleanup; only the remote `tar` needs a fresh exec
            // channel, and that is paced by the global handshake lease.
            SftpSession* sftpSess = nullptr;
            if (sftp) {
                SftpResult r = sftpSessionFor(
                    workerIndex, req.ssh, req.trustedHostKeyHex, hkPolicy,
                    &job->ctl, 3, {}, &sftpSess);
                if (!r.ok()) {
                    error = "sftp open: " + r.message;
                    finalState = r.status == SftpStatus::Canceled
                        ? TransferState::Canceled : TransferState::Failed;
                }
            } else {
                FtpSession f;
                FtpResult r = f.open(req.ftp);
                if (!r.ok()) {
                    error = "ftp open: " + r.message;
                    finalState = TransferState::Failed;
                } else {
                    f.setProgressCallback([&](std::uint64_t m, std::uint64_t t) {
                        emitProgress(m, t);
                    });
                    FtpResult tr = f.upload(tmp, remoteArchive, 0, &moved, &job->ctl);
                    if (tr.status == FtpStatus::Canceled) finalState = TransferState::Canceled;
                    else if (!tr.ok()) { error = tr.message; finalState = TransferState::Failed; }
                }
            }

            if (sftp && finalState == TransferState::Done) {
                SftpProgressScope progressScope{sftpSess};
                // Make the target directory (and its parents) via SFTP, then
                // stream the archive up and unpack it on the remote. Plain
                // `tar -xf` is used when the host has no zstd executable.
                ensureRemoteDirSftp(*sftpSess, req.remotePath,
                                    remoteDirScope(req), remoteDirMu_,
                                    remoteDirsReady_);
                sftpSess->mkdir(req.remotePath);
                sftpSess->setProgressCallback([&](std::uint64_t m, std::uint64_t t) {
                    emitProgress(m, t);
                });
                SftpResult tr = sftpSess->upload(tmp, remoteArchive, 0, &moved,
                                                &job->ctl);
                progressScope.reset();
                if (tr.status == SftpStatus::Canceled) {
                    finalState = TransferState::Canceled;
                } else if (!tr.ok()) {
                    error = tr.message;
                    finalState = TransferState::Failed;
                    if (isTransientSftpError(tr))
                        releaseSftpSession(workerIndex);
                } else {
                    std::string cmdErr;
                    const std::string cmd = std::string(useZstd
                            ? "tar --zstd -xf " : "tar -xf ") +
                        shQuote(remoteArchive) + " -C " + shQuote(req.remotePath);
                    if (!runRemoteCommand(req.ssh, cmd, req.trustedHostKeyHex,
                                          hkPolicy, &cmdErr)) {
                        // The archive transferred but the remote could not
                        // unpack it. Surface as a real failure so the user
                        // notices instead of silently leaving a .tar.zst.
                        error = "远端自动解压失败：" + cmdErr +
                                "（压缩包已上传：" + remoteArchive + "）";
                        finalState = TransferState::Failed;
                    } else {
                        sftpSess->removeFile(remoteArchive);
                    }
                }
            } else if (!sftp && finalState == TransferState::Done) {
                // Defensive: FTP has no exec channel, so a dirArchive upload
                // can never auto-extract. The UI already avoids routing FTP
                // folders here; if one slips through, fail loudly rather than
                // leaving an un-extractable archive.
                error = "FTP 无法在远端自动解压，请用普通递归上传";
                finalState = TransferState::Failed;
            }
            std::remove(tmp.c_str());
        }
    } else {
        // --- download ----------------------------------------------------
        if (!sftp) {
            // FTP cannot pack on the remote; the caller should have routed
            // this to the per-file tree transfer instead.
            error = "FTP 无法在远端打包文件夹，请用普通递归下载";
            finalState = TransferState::Failed;
        } else {
            const std::string remoteArchive = req.remotePath + archiveExt;
            // 1) pack on the remote via exec.
            std::string cmdErr;
            const std::string cmd = std::string(useZstd
                    ? "tar --zstd -cf " : "tar -cf ") +
                shQuote(remoteArchive) + " -C " + shQuote(req.remotePath) + " .";
            if (!runRemoteCommand(req.ssh, cmd, req.trustedHostKeyHex,
                                  hkPolicy, &cmdErr)) {
                error = "远端打包失败: " + cmdErr;
                finalState = TransferState::Failed;
            } else {
                // 2) download the archive.
                const std::string tmp = req.localPath + ".dirarchive.tmp";
                SftpSession* sftpSess = nullptr;
                SftpResult r = sftpSessionFor(
                    workerIndex, req.ssh, req.trustedHostKeyHex, hkPolicy,
                    &job->ctl, 3, {}, &sftpSess);
                std::uint64_t moved = 0;
                if (!r.ok()) {
                    error = "sftp open: " + r.message;
                    finalState = r.status == SftpStatus::Canceled
                        ? TransferState::Canceled : TransferState::Failed;
                } else {
                    SftpProgressScope progressScope{sftpSess};
                    sftpSess->setProgressCallback(
                        [&](std::uint64_t m, std::uint64_t t) {
                            emitProgress(m, t);
                        });
                    SftpResult tr = sftpSess->download(remoteArchive, tmp, 0,
                                                      &moved, &job->ctl);
                    progressScope.reset();
                    if (tr.status == SftpStatus::Canceled) {
                        finalState = TransferState::Canceled;
                        std::remove(tmp.c_str());
                    } else if (!tr.ok()) {
                        error = tr.message;
                        finalState = TransferState::Failed;
                        std::remove(tmp.c_str());
                        if (isTransientSftpError(tr))
                            releaseSftpSession(workerIndex);
                    } else {
                        // 3) extract locally. Guard before creating the
                        //    destination: if a same-named FILE is already
                        //    there (or the remote path was misclassified as
                        //    a folder), creating a directory here is exactly
                        //    what turns "xxx.conf" into a folder.
                        const DWORD dstAttrs = GetFileAttributesW(
                            toWide(req.localPath).c_str());
                        if (dstAttrs != INVALID_FILE_ATTRIBUTES &&
                            !(dstAttrs & FILE_ATTRIBUTE_DIRECTORY)) {
                            error = "目标已是同名文件，无法作为文件夹解压：" +
                                    req.localPath;
                            finalState = TransferState::Failed;
                            std::remove(tmp.c_str());
                        } else {
                            if (dstAttrs == INVALID_FILE_ATTRIBUTES)
                                createDirUtf8(req.localPath);
                            const DirArchiveStatus as = useZstd
                                ? extractArchive(tmp, req.localPath)
                                : extractArchiveRaw(tmp, req.localPath);
                            std::remove(tmp.c_str());
                            if (as != DirArchiveStatus::Ok) {
                                error = std::string("解压失败: ") +
                                        dirArchiveStatusName(as);
                                finalState = TransferState::Failed;
                            } else {
                                // Remove the remote archive now that we have
                                // it unpacked locally.
                                SftpResult rr = sftpSess->removeFile(remoteArchive);
                                (void)rr;
                            }
                        }
                    }
                }
            }
        }
    }

    TransferEvent fe;
    fe.jobId = job->id;
    fe.kind = TransferEvent::Kind::Finished;
    fe.state = finalState;
    fe.mode = TransferMode::Ftz1;
    fe.progress = tp;
    fe.error = error;
    fe.localPath = req.localPath;
    fe.remotePath = req.remotePath;
    fe.direction = req.direction;
    job->state = finalState;
    emitEvent(fe);

    if (journal_ && journal_->enabled()) {
        std::lock_guard<std::mutex> lk(journalMu_);
        std::string jerr;
        journal_->remove(job->id, &jerr);
    }
}

}  // namespace ftpflow
