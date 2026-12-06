// ftpflow -- SSH exec channel implementation (libssh2).
// Part of core.lib: pure C++17 + Win32, no Qt.
//
// Without FTPFLOW_HAVE_LIBSSH2 the whole file degrades to "engine
// unavailable" stubs, so the CLI/tests always link.
#include "ftpflow/ssh_exec.hpp"

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>

#if defined(FTPFLOW_HAVE_LIBSSH2)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <libssh2.h>
#else
// Stub build: nothing to include.
#endif

namespace ftpflow {

namespace {

constexpr auto kSshHandshakeSpacing = std::chrono::milliseconds(120);
std::mutex gSshHandshakeMu;
std::condition_variable gSshHandshakeCv;
unsigned gSshHandshakeLimit = 2;
unsigned gSshHandshakeInFlight = 0;
std::chrono::steady_clock::time_point gNextSshHandshake;

}  // namespace

void setSshHandshakeLimit(unsigned limit) {
    if (limit == 0) limit = 1;
    if (limit > 64) limit = 64;
    {
        std::lock_guard<std::mutex> lk(gSshHandshakeMu);
        gSshHandshakeLimit = limit;
    }
    gSshHandshakeCv.notify_all();
}

unsigned sshHandshakeLimit() {
    std::lock_guard<std::mutex> lk(gSshHandshakeMu);
    return gSshHandshakeLimit;
}

unsigned sshHandshakesInFlight() {
    std::lock_guard<std::mutex> lk(gSshHandshakeMu);
    return gSshHandshakeInFlight;
}

SshHandshakeLease::SshHandshakeLease() {
    std::unique_lock<std::mutex> lk(gSshHandshakeMu);
    for (;;) {
        gSshHandshakeCv.wait(lk, [] {
            return gSshHandshakeInFlight < gSshHandshakeLimit;
        });
        const auto now = std::chrono::steady_clock::now();
        if (now >= gNextSshHandshake) {
            ++gSshHandshakeInFlight;
            gNextSshHandshake = now + kSshHandshakeSpacing;
            return;
        }
        // Timed wait without a predicate: after waking, re-check both the
        // concurrency cap and the spacing deadline. Only one waiting thread
        // gets the next slot; the others go back to sleep.
        gSshHandshakeCv.wait_until(lk, gNextSshHandshake);
    }
}

void SshHandshakeLease::release() {
    if (!held_) return;
    held_ = false;
    {
        std::lock_guard<std::mutex> lk(gSshHandshakeMu);
        if (gSshHandshakeInFlight > 0) --gSshHandshakeInFlight;
    }
    gSshHandshakeCv.notify_all();
}

SshHandshakeLease::~SshHandshakeLease() { release(); }

#if defined(FTPFLOW_HAVE_LIBSSH2)

struct SshExec::Impl {
    LIBSSH2_SESSION* session = nullptr;
    LIBSSH2_CHANNEL* channel = nullptr;
    SOCKET sock = INVALID_SOCKET;
    std::vector<std::uint8_t> pendingWrite;  // unwritten stdin backlog

    std::function<void(const void*, std::size_t)> onStdout;
    std::function<void(const void*, std::size_t)> onStderr;

    static std::string hexOf(const unsigned char* p, std::size_t n) {
        static const char* kHex = "0123456789abcdef";
        std::string s;
        s.reserve(n * 2);
        for (std::size_t i = 0; i < n; ++i) {
            s.push_back(kHex[p[i] >> 4]);
            s.push_back(kHex[p[i] & 0xF]);
        }
        return s;
    }
};

namespace {

struct WsaGuard {
    bool ok = false;
    WsaGuard() {
        WSADATA d;
        ok = WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }
    ~WsaGuard() { if (ok) WSACleanup(); }
};

// Waits on a socket until readable/writable, bounded by timeoutMs.
bool waitSocket(SOCKET s, bool writable, int timeoutMs) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(s, &fds);
    timeval tv{(long)(timeoutMs / 1000), (long)((timeoutMs % 1000) * 1000)};
    const int rc = select(0, writable ? nullptr : &fds,
                          writable ? &fds : nullptr, nullptr, &tv);
    return rc > 0;
}

SshResult mapSshErr(SshStatus st, const char* what, LIBSSH2_SESSION* sess) {
    SshResult r;
    r.status = st;
    int err = 0;
    std::string msg;
    if (sess) {
        err = libssh2_session_last_errno(sess);
        char* raw = nullptr;  // points at libssh2-internal storage when ok
        libssh2_session_last_error(sess, &raw, nullptr, 0);
        if (raw) msg = raw;
    }
    r.libssh2Errno = err;
    r.message = std::string(what) + (msg.empty() ? "" : ": ") + msg;
    return r;
}

}  // namespace

SshExec::SshExec(HostKeyPolicy policy) : policy_(policy) {
    static WsaGuard g_wsa;  // process-wide Winsock init
}

SshExec::~SshExec() { close(); delete impl_; }

// Shared front half: resolve -> connect -> handshake -> host-key verify ->
// auth -> open session channel. On success impl_->channel is valid and the
// caller must still start the channel (exec or pty+shell).
SshResult SshExec::connectSession(
        const SshEndpoint& ep,
        const std::vector<std::string>& trustedHostKeyHex,
        std::string* acceptedHostKeyHex) {
    if (impl_ == nullptr) impl_ = new Impl();
    close();
    SshHandshakeLease handshakeLease;

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    char portStr[16];
    std::snprintf(portStr, sizeof(portStr), "%u", (unsigned)ep.port);
    if (getaddrinfo(ep.host.c_str(), portStr, &hints, &res) != 0 || !res) {
        SshResult r; r.status = SshStatus::ConnectFailed;
        r.message = "cannot resolve " + ep.host;
        return r;
    }
    impl_->sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (impl_->sock == INVALID_SOCKET ||
        connect(impl_->sock, res->ai_addr, (int)res->ai_addrlen) != 0) {
        freeaddrinfo(res);
        SshResult r; r.status = SshStatus::ConnectFailed;
        r.message = "connect failed: " + ep.host + ":" + portStr;
        if (impl_->sock != INVALID_SOCKET) { closesocket(impl_->sock); impl_->sock = INVALID_SOCKET; }
        return r;
    }
    freeaddrinfo(res);

    impl_->session = libssh2_session_init();
    if (!impl_->session) { close(); return {SshStatus::HandshakeFailed, "session_init"}; }
    libssh2_session_set_blocking(impl_->session, 0);

    int rc = 0;
    // Bound the banner exchange. A throttled sshd can accept the TCP
    // connection and then stay silent; without a deadline libssh2 keeps
    // returning EAGAIN forever and the UI appears frozen.
    const auto bannerDeadline = std::chrono::steady_clock::now() +
                                std::chrono::seconds(20);
    while ((rc = libssh2_session_handshake(impl_->session, (int)impl_->sock))
           == LIBSSH2_ERROR_EAGAIN) {
        if (std::chrono::steady_clock::now() >= bannerDeadline) {
            close();
            return {SshStatus::HandshakeFailed,
                    "handshake timed out waiting for SSH banner"};
        }
        waitSocket(impl_->sock, true, 5000);
    }
    if (rc != 0) {
        SshResult r = mapSshErr(SshStatus::HandshakeFailed, "handshake", impl_->session);
        close();
        return r;
    }

    // Host key verification: exact match of the full public key blob.
    {
        std::size_t keyLen = 0;
        int type = 0;
        const char* key = libssh2_session_hostkey(impl_->session, &keyLen, &type);
        if (!key || keyLen == 0) { close(); return {SshStatus::HandshakeFailed, "no host key"}; }
        const std::string hex = Impl::hexOf(
            reinterpret_cast<const unsigned char*>(key), keyLen);
        bool trusted = false;
        for (const std::string& t : trustedHostKeyHex) {
            if (t == hex) { trusted = true; break; }
        }
        if (!trusted && policy_ == HostKeyPolicy::Strict) {
            close();
            SshResult r; r.status = SshStatus::HostKeyRejected;
            r.message = "unknown host key sha256-blob " + hex.substr(0, 32) + "...";
            r.observedHostKeyHex = hex;   // full blob, for fingerprint display
            return r;
        }
        if (!trusted && acceptedHostKeyHex) *acceptedHostKeyHex = hex;
    }

    // Authentication: private key when provided, else password.
    if (!ep.privateKeyPem.empty()) {
        while ((rc = libssh2_userauth_publickey_frommemory(
                    impl_->session, ep.user.c_str(), ep.user.size(),
                    nullptr, 0,
                    ep.privateKeyPem.data(), ep.privateKeyPem.size(),
                    ep.privateKeyPassphrase.empty()
                        ? nullptr : ep.privateKeyPassphrase.c_str()))
               == LIBSSH2_ERROR_EAGAIN) {
            waitSocket(impl_->sock, true, 5000);
        }
    } else {
        while ((rc = libssh2_userauth_password(impl_->session, ep.user.c_str(),
                                                ep.password.c_str()))
               == LIBSSH2_ERROR_EAGAIN) {
            waitSocket(impl_->sock, true, 5000);
        }
    }
    if (rc != 0) {
        SshResult r = mapSshErr(SshStatus::AuthFailed, "auth", impl_->session);
        close();
        return r;
    }
    // Authenticated: this TCP connection no longer consumes an sshd
    // MaxStartups slot. Let the next waiting handshake proceed.
    handshakeLease.release();

    while ((impl_->channel = libssh2_channel_open_session(impl_->session))
           == nullptr && libssh2_session_last_errno(impl_->session) == LIBSSH2_ERROR_EAGAIN) {
        waitSocket(impl_->sock, false, 5000);
    }
    if (!impl_->channel) {
        SshResult r = mapSshErr(SshStatus::ChannelFailed, "open channel", impl_->session);
        close();
        return r;
    }
    return {};
}

SshResult SshExec::open(const SshEndpoint& ep,
                        const std::string& command,
                        const std::vector<std::string>& trustedHostKeyHex,
                        std::string* acceptedHostKeyHex) {
    SshResult r = connectSession(ep, trustedHostKeyHex, acceptedHostKeyHex);
    if (!r.ok()) return r;

    int rc = 0;
    while ((rc = libssh2_channel_exec(impl_->channel, command.c_str()))
           == LIBSSH2_ERROR_EAGAIN) {
        waitSocket(impl_->sock, true, 5000);
    }
    if (rc != 0) {
        SshResult e = mapSshErr(SshStatus::ChannelFailed, "exec", impl_->session);
        close();
        return e;
    }

    state_ = State::Open;
    exitCode_ = -1;
    return {};
}

SshResult SshExec::openShell(const SshEndpoint& ep,
                             const std::vector<std::string>& trustedHostKeyHex,
                             int cols, int rows,
                             std::string* acceptedHostKeyHex) {
    SshResult r = connectSession(ep, trustedHostKeyHex, acceptedHostKeyHex);
    if (!r.ok()) return r;

    // Request a PTY of the given size. "xterm-256color" advertises 256-color
    // and mouse support; most servers honor it.
    int rc = 0;
    while ((rc = libssh2_channel_request_pty_ex(
                impl_->channel, "xterm-256color", sizeof("xterm-256color") - 1,
                nullptr, 0, cols, rows, 0, 0))
           == LIBSSH2_ERROR_EAGAIN) {
        waitSocket(impl_->sock, true, 5000);
    }
    if (rc != 0) {
        SshResult e = mapSshErr(SshStatus::ChannelFailed, "request pty", impl_->session);
        close();
        return e;
    }

    // Start the login shell on the PTY.
    while ((rc = libssh2_channel_shell(impl_->channel))
           == LIBSSH2_ERROR_EAGAIN) {
        waitSocket(impl_->sock, true, 5000);
    }
    if (rc != 0) {
        SshResult e = mapSshErr(SshStatus::ChannelFailed, "shell", impl_->session);
        close();
        return e;
    }

    state_ = State::Open;
    exitCode_ = -1;
    return {};
}

SshResult SshExec::resize(int cols, int rows) {
    if (state_ != State::Open || !impl_ || !impl_->channel) {
        return {SshStatus::Closed, "channel not open"};
    }
    int rc = 0;
    while ((rc = libssh2_channel_request_pty_size_ex(
                impl_->channel, cols, rows, 0, 0))
           == LIBSSH2_ERROR_EAGAIN) {
        waitSocket(impl_->sock, true, 5000);
    }
    if (rc != 0) {
        return mapSshErr(SshStatus::ChannelFailed, "resize pty", impl_->session);
    }
    return {};
}

SshResult SshExec::write(const void* data, std::size_t len, int timeoutMs) {
    if (state_ != State::Open || !impl_ || !impl_->channel) {
        return {SshStatus::Closed, "channel not open"};
    }
    const auto* p = static_cast<const std::uint8_t*>(data);
    impl_->pendingWrite.insert(impl_->pendingWrite.end(), p, p + len);

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    while (!impl_->pendingWrite.empty()) {
        auto n = libssh2_channel_write(impl_->channel,
            reinterpret_cast<const char*>(impl_->pendingWrite.data()),
            impl_->pendingWrite.size());
        if (n == LIBSSH2_ERROR_EAGAIN) {
            if (std::chrono::steady_clock::now() > deadline) {
                return {SshStatus::IoError, "write timeout"};
            }
            waitSocket(impl_->sock, true, 100);
            continue;
        }
        if (n < 0) {
            return mapSshErr(SshStatus::IoError, "channel write", impl_->session);
        }
        impl_->pendingWrite.erase(impl_->pendingWrite.begin(),
                                  impl_->pendingWrite.begin() + n);
        stats_.bytesWritten += (std::uint64_t)n;
    }
    return {};
}

SshResult SshExec::sendEof() {
    if (state_ != State::Open || !impl_ || !impl_->channel) {
        return {SshStatus::Closed, "channel not open"};
    }
    int rc = 0;
    while ((rc = libssh2_channel_send_eof(impl_->channel))
           == LIBSSH2_ERROR_EAGAIN) {
        waitSocket(impl_->sock, true, 5000);
    }
    if (rc != 0) {
        return mapSshErr(SshStatus::IoError, "send eof", impl_->session);
    }
    return {};
}

void SshExec::setStdoutSink(std::function<void(const void*, std::size_t)> fn) {
    if (impl_ == nullptr) impl_ = new Impl();
    impl_->onStdout = std::move(fn);
}
void SshExec::setStderrSink(std::function<void(const void*, std::size_t)> fn) {
    if (impl_ == nullptr) impl_ = new Impl();
    impl_->onStderr = std::move(fn);
}

bool SshExec::pump(int timeoutMs) {
    if (state_ != State::Open || !impl_ || !impl_->channel) return false;

    char buf[64 * 1024];
    bool gotData = true;
    while (gotData) {
        gotData = false;
        for (int stream = 0; stream <= 1; ++stream) {  // 0 = stdout, 1 = stderr
            auto n = (stream == 0)
                ? libssh2_channel_read(impl_->channel, buf, sizeof(buf))
                : libssh2_channel_read_stderr(impl_->channel, buf, sizeof(buf));
            if (n == LIBSSH2_ERROR_EAGAIN) continue;
            if (n > 0) {
                stats_.bytesRead += (std::uint64_t)n;
                if (stream == 0 && impl_->onStdout) impl_->onStdout(buf, (std::size_t)n);
                if (stream == 1 && impl_->onStderr) impl_->onStderr(buf, (std::size_t)n);
                gotData = true;
                continue;
            }
            if (n < 0) {
                // A real read error (socket died, channel closed, ...).
                // Swallowing it here used to spin the caller's pump loop
                // forever (waitSocket on a dead socket returns at once).
                // Stop pumping and tear the channel down instead.
                close();
                return false;
            }
            // n == 0: EOF on this stream; keep polling the other one.
        }
    }

    if (libssh2_channel_eof(impl_->channel)) {
        // The exit status arrives in a channel-close message that must be
        // consumed on a non-blocking session. Loop wait_closed until it
        // stops returning EAGAIN, then read the status. Bounded so a peer
        // that never sends the close cannot stall us forever.
        int wc;
        int closeWaits = 0;
        while ((wc = libssh2_channel_wait_closed(impl_->channel))
               == LIBSSH2_ERROR_EAGAIN && closeWaits < 150) {
            ++closeWaits;
            waitSocket(impl_->sock, false, 200);
        }
        exitCode_ = libssh2_channel_get_exit_status(impl_->channel);
        close();
        return false;
    }
    waitSocket(impl_->sock, false, timeoutMs);
    return true;
}

void SshExec::close() {
    if (impl_) {
        if (impl_->channel) {
            libssh2_channel_send_eof(impl_->channel);
            libssh2_channel_wait_closed(impl_->channel);
            libssh2_channel_free(impl_->channel);
            impl_->channel = nullptr;
        }
        if (impl_->session) {
            libssh2_session_disconnect(impl_->session, "bye");
            libssh2_session_free(impl_->session);
            impl_->session = nullptr;
        }
        if (impl_->sock != INVALID_SOCKET) {
            closesocket(impl_->sock);
            impl_->sock = INVALID_SOCKET;
        }
        impl_->pendingWrite.clear();
    }
    if (state_ == State::Open) state_ = State::Closed;
}

int SshExec::exitCode() const { return exitCode_; }

#else  // !FTPFLOW_HAVE_LIBSSH2

// Stub build: Impl stays empty so `delete impl_` (always nullptr here) is
// well-formed without the libssh2-based definition.
struct SshExec::Impl {};

SshExec::SshExec(HostKeyPolicy policy) : policy_(policy) {}
SshExec::~SshExec() { delete impl_; }

SshResult SshExec::open(const SshEndpoint&, const std::string&,
                        const std::vector<std::string>&, std::string*) {
    return {SshStatus::EngineUnavailable,
            "built without libssh2 (build with FTPFLOW_WITH_LIBSSH2 / --full preset)"};
}
SshResult SshExec::connectSession(const SshEndpoint&,
                                  const std::vector<std::string>&,
                                  std::string*) {
    return {SshStatus::EngineUnavailable, "built without libssh2"};
}
SshResult SshExec::openShell(const SshEndpoint&,
                             const std::vector<std::string>&, int, int,
                             std::string*) {
    return {SshStatus::EngineUnavailable, "built without libssh2"};
}
SshResult SshExec::resize(int, int) {
    return {SshStatus::EngineUnavailable, "built without libssh2"};
}
SshResult SshExec::write(const void*, std::size_t, int) {
    return {SshStatus::EngineUnavailable, "built without libssh2"};
}
SshResult SshExec::sendEof() {
    return {SshStatus::EngineUnavailable, "built without libssh2"};
}
bool SshExec::pump(int) { return false; }
void SshExec::close() {}
int SshExec::exitCode() const { return -1; }

#endif

}  // namespace ftpflow
