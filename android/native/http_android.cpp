// trg/download.h on Android: TRG's backend runs the system's curl, which Android does not have. The same contract is
// served here over sockets and the OpenSSL the online client links, trusting Android's system CA store.
#include "trg/download.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#include <dirent.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>

#include "net/websocket.h"
#include "trg/platform.h"

namespace trg {
namespace {

using Clock = std::chrono::steady_clock;
using Sink = std::function<bool(const char*, size_t)>;

constexpr const char* kTooSlow = "The server took too long to answer.";
constexpr const char* kInterrupted = "The download was interrupted.";
constexpr const char* kUnreachable = "Could not reach the server. Check your internet connection and try again.";
constexpr const char* kTooMuch = "The server sent more data than expected.";
constexpr const char* kTooManyRedirects = "The server redirected too many times.";
constexpr const char* kInsecureRedirect = "The server redirected to an insecure address.";
constexpr const char* kBadAddress = "Not a valid web address.";
constexpr const char* kNotAllowed = "The download address is not allowed.";
constexpr const char* kNotSaved = "The download could not be saved.";
constexpr const char* kCancelled = "Cancelled.";
constexpr size_t kMaxHeaderBytes = size_t(64) << 10;

std::string Lower(std::string text) {
    for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool ValidOptions(const HttpOptions& options) {
    if (options.user_agent.find_first_of("\r\n") != std::string::npos) return false;
    for (const HttpHeader& header : options.headers) {
        if (header.name.empty()) return false;
        for (const char c : header.name)
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_') return false;
        if (header.value.find_first_of(std::string("\r\n\0", 3)) != std::string::npos) return false;
    }
    return true;
}

struct Url {
    std::string scheme;
    std::string host;
    int port = 0;
    std::string target;

    bool Secure() const { return scheme == "https"; }
    bool SameOrigin(const Url& other) const { return scheme == other.scheme && host == other.host && port == other.port; }
    bool DefaultPort() const { return port == (Secure() ? 443 : 80); }
    std::string Authority() const {
        const std::string name = host.find(':') != std::string::npos ? "[" + host + "]" : host;
        return DefaultPort() ? name : name + ":" + std::to_string(port);
    }
    std::string Origin() const { return scheme + "://" + Authority(); }
};

bool ParseUrl(const std::string& url, Url& out) {
    for (const char c : url)
        if (static_cast<unsigned char>(c) <= 0x20 || static_cast<unsigned char>(c) >= 0x7f || c == '\\') return false;
    const size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return false;
    out.scheme = Lower(url.substr(0, scheme_end));
    if (out.scheme != "https" && out.scheme != "http") return false;
    std::string rest = url.substr(scheme_end + 3);
    if (const size_t fragment = rest.find('#'); fragment != std::string::npos) rest.resize(fragment);
    const size_t authority_end = rest.find_first_of("/?");
    const std::string authority = rest.substr(0, authority_end);
    out.target = authority_end == std::string::npos ? "/" : rest.substr(authority_end);
    if (out.target[0] == '?') out.target.insert(out.target.begin(), '/');
    if (authority.empty() || authority.find('@') != std::string::npos) return false;
    std::string port_text;
    if (authority[0] == '[') {
        const size_t close = authority.find(']');
        if (close == std::string::npos) return false;
        out.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') return false;
            port_text = authority.substr(close + 2);
        }
    } else {
        const size_t colon = authority.rfind(':');
        out.host = authority.substr(0, colon);
        if (colon != std::string::npos) port_text = authority.substr(colon + 1);
    }
    if (out.host.empty()) return false;
    for (const char c : out.host)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '_' && c != ':') return false;
    out.host = Lower(out.host);
    out.port = out.Secure() ? 443 : 80;
    if (!port_text.empty()) {
        char* end = nullptr;
        const long port = std::strtol(port_text.c_str(), &end, 10);
        if (*end != '\0' || port <= 0 || port > 65535) return false;
        out.port = int(port);
    }
    return true;
}

std::string ResolveLocation(const Url& base, const std::string& location) {
    if (location.rfind("https://", 0) == 0 || location.rfind("http://", 0) == 0) return location;
    if (location.rfind("//", 0) == 0) return base.scheme + ":" + location;
    if (!location.empty() && location[0] == '/') return base.Origin() + location;
    std::string directory = base.target.substr(0, base.target.find('?'));
    directory.resize(directory.rfind('/') + 1);
    return base.Origin() + directory + location;
}

bool IsRedirectStatus(int status) { return status == 301 || status == 302 || status == 303 || status == 307 || status == 308; }

std::string StatusError(HttpReport& report) {
    report.transient = report.status == 408 || report.status == 429 || report.status == 500 || report.status == 502 ||
                       report.status == 503 || report.status == 504;
    return "The server answered " + std::to_string(report.status) + ".";
}

long long ElapsedMs(Clock::time_point since) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - since).count();
}

void LogResult(const HttpOptions& options, const HttpReport& report, const char* outcome, Clock::time_point started) {
    if (!options.log) return;
    options.log("http " + (options.operation.empty() ? std::string("request") : options.operation) + ": " + outcome +
                " host=" + report.host + " status=" + std::to_string(report.status) +
                " error=" + std::to_string(report.system_error) + " bytes=" + std::to_string(report.bytes) + "/" +
                std::to_string(report.expected) + " redirects=" + std::to_string(report.redirects) +
                " elapsed_ms=" + std::to_string(ElapsedMs(started)));
}

enum class Wait { kReady, kTimeout, kCancelled, kFailed };

class Stream {
public:
    Stream(Task* task, HttpReport& report) : task_(task), report_(report) {}
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;
    ~Stream() {
        if (ssl_) SSL_free(ssl_);
        if (context_) SSL_CTX_free(context_);
        if (fd_ >= 0) ::close(fd_);
    }

    std::string Open(const Url& url, Clock::time_point deadline) {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* found = nullptr;
        if (getaddrinfo(url.host.c_str(), std::to_string(url.port).c_str(), &hints, &found) != 0 || !found) {
            report_.transient = true;
            return kUnreachable;
        }
        Wait last = Wait::kFailed;
        for (const addrinfo* p = found; p && fd_ < 0; p = p->ai_next) {
            fd_ = socket(p->ai_family, p->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, p->ai_protocol);
            if (fd_ < 0) continue;
            int so_error = 0;
            socklen_t length = sizeof(so_error);
            if (::connect(fd_, p->ai_addr, p->ai_addrlen) == 0) break;
            if (errno == EINPROGRESS && (last = Await(POLLOUT, deadline)) == Wait::kReady &&
                getsockopt(fd_, SOL_SOCKET, SO_ERROR, &so_error, &length) == 0 && !so_error)
                break;
            report_.system_error = so_error ? unsigned(so_error) : unsigned(errno);
            ::close(fd_), fd_ = -1;
            if (last == Wait::kCancelled || last == Wait::kTimeout) break;
        }
        freeaddrinfo(found);
        if (fd_ < 0) return Failure(last, kUnreachable);
        return url.Secure() ? Handshake(url.host, deadline) : std::string();
    }

    std::string Write(const std::string& data, Clock::time_point deadline) {
        for (size_t sent = 0; sent < data.size();) {
            int e = SSL_ERROR_WANT_WRITE;
            ssize_t n;
            if (ssl_) {
                n = SSL_write(ssl_, data.data() + sent, int(data.size() - sent));
                if (n <= 0) e = SSL_get_error(ssl_, int(n));
            } else {
                n = ::send(fd_, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
                if (n < 0 && errno != EAGAIN && errno != EINTR) e = SSL_ERROR_SYSCALL;
            }
            if (n > 0) {
                sent += size_t(n);
                continue;
            }
            if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) return Failure(Wait::kFailed, kUnreachable);
            if (const Wait w = Await(e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, deadline); w != Wait::kReady)
                return Failure(w, kUnreachable);
        }
        return {};
    }

    // Bytes read, 0 at the end of the stream, or -1 with `error` set.
    ssize_t Read(char* out, size_t size, Clock::time_point deadline, std::string& error, const char* failure) {
        for (;;) {
            int e = SSL_ERROR_WANT_READ;
            ssize_t n;
            if (ssl_) {
                n = SSL_read(ssl_, out, int(std::min<size_t>(size, 1 << 30)));
                if (n > 0) return n;
                e = SSL_get_error(ssl_, int(n));
                if (e == SSL_ERROR_ZERO_RETURN) return 0;
            } else {
                n = ::recv(fd_, out, size, 0);
                if (n >= 0) return n;
                if (errno != EAGAIN && errno != EINTR) e = SSL_ERROR_SYSCALL;
            }
            if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) {
                // A peer that closes without close_notify ends the body the same way a plain socket does.
                if (ssl_ && e == SSL_ERROR_SYSCALL && n == 0) return 0;
                ERR_clear_error();
                error = Failure(Wait::kFailed, failure);
                return -1;
            }
            if (const Wait w = Await(e == SSL_ERROR_WANT_WRITE ? POLLOUT : POLLIN, deadline); w != Wait::kReady) {
                error = Failure(w, failure);
                return -1;
            }
        }
    }

private:
    std::string Handshake(const std::string& host, Clock::time_point deadline) {
        context_ = SSL_CTX_new(TLS_client_method());
        if (!context_) return kUnreachable;
        SSL_CTX_set_min_proto_version(context_, TLS1_2_VERSION);
        SSL_CTX_set_default_verify_paths(context_);
        const std::string directory = dcp::net::system_ca_directory(
            [](const std::string& path) { return access(path.c_str(), R_OK | X_OK) == 0; });
        // Android's CA files are not named by OpenSSL's subject hashes, so each one is loaded.
        if (DIR* listing = directory.empty() ? nullptr : opendir(directory.c_str())) {
            for (const dirent* entry; (entry = readdir(listing));)
                if (entry->d_name[0] != '.')
                    SSL_CTX_load_verify_file(context_, (directory + "/" + entry->d_name).c_str());
            closedir(listing);
        }
        ERR_clear_error();
        SSL_CTX_set_verify(context_, SSL_VERIFY_PEER, nullptr);
        ssl_ = SSL_new(context_);
        if (!ssl_) return kUnreachable;
        SSL_set_fd(ssl_, fd_);
        SSL_set_tlsext_host_name(ssl_, host.c_str());
        SSL_set1_host(ssl_, host.c_str());
        for (;;) {
            const int r = SSL_connect(ssl_);
            if (r == 1) return {};
            const int e = SSL_get_error(ssl_, r);
            if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) {
                report_.system_error = unsigned(ERR_peek_last_error());
                ERR_clear_error();
                return kUnreachable;
            }
            if (const Wait w = Await(e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, deadline); w != Wait::kReady)
                return Failure(w, kUnreachable);
        }
    }

    // Polls in short slices so a cancelled task stops within a tenth of a second.
    Wait Await(short events, Clock::time_point deadline) {
        for (;;) {
            if (task_ && task_->cancelled()) return Wait::kCancelled;
            const auto now = Clock::now();
            if (now >= deadline) return Wait::kTimeout;
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            pollfd pfd{fd_, events, 0};
            const int ready = poll(&pfd, 1, int(std::min<long long>(left + 1, 100)));
            if (ready > 0) return Wait::kReady;
            if (ready < 0 && errno != EINTR) return Wait::kFailed;
        }
    }

    std::string Failure(Wait wait, const char* failure) {
        if (wait == Wait::kCancelled) {
            report_.cancelled = true;
            return kCancelled;
        }
        report_.transient = true;
        if (wait == Wait::kTimeout) {
            report_.timed_out = true;
            return kTooSlow;
        }
        if (failure == kInterrupted) report_.interrupted = true;
        return failure;
    }

    Task* task_;
    HttpReport& report_;
    int fd_ = -1;
    SSL_CTX* context_ = nullptr;
    SSL* ssl_ = nullptr;
};

enum class Hop { kDone, kRedirect, kFailed };

Clock::time_point Earliest(Clock::time_point a, Clock::time_point b) { return std::min(a, b); }

Clock::time_point After(int milliseconds) { return Clock::now() + std::chrono::milliseconds(std::max(milliseconds, 1)); }

std::string HeaderValue(const std::string& headers, const char* name) {
    const std::string lower = Lower(headers);
    const std::string key = std::string("\r\n") + name + ":";
    const size_t at = lower.find(key);
    if (at == std::string::npos) return {};
    size_t begin = at + key.size();
    const size_t end = headers.find("\r\n", begin);
    while (begin < end && (headers[begin] == ' ' || headers[begin] == '\t')) ++begin;
    std::string value = headers.substr(begin, end - begin);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
    return value;
}

// Decodes a chunked body as it arrives; `Feed` returns false when the sink refused data or the framing is invalid.
class Chunked {
public:
    explicit Chunked(const std::function<bool(const char*, size_t)>& deliver) : deliver_(deliver) {}

    bool Feed(const char* data, size_t size, bool& bad) {
        pending_.append(data, size);
        size_t at = 0;
        while (!done_) {
            if (remaining_ > 0) {
                const size_t take = size_t(std::min<unsigned long long>(remaining_, pending_.size() - at));
                if (!take) break;
                if (!deliver_(pending_.data() + at, take)) return false;
                at += take;
                remaining_ -= take;
                if (!remaining_) skip_crlf_ = true;
                continue;
            }
            const size_t line = pending_.find("\r\n", at);
            if (line == std::string::npos) {
                if (pending_.size() - at > 1024) return !(bad = true);
                break;
            }
            if (skip_crlf_) {
                if (line != at) return !(bad = true);
                skip_crlf_ = false;
                at = line + 2;
                continue;
            }
            char* end = nullptr;
            const std::string size_text = pending_.substr(at, line - at);
            const unsigned long long chunk = std::strtoull(size_text.c_str(), &end, 16);
            if (end == size_text.c_str()) return !(bad = true);
            at = line + 2;
            if (!chunk) done_ = true;
            remaining_ = chunk;
        }
        pending_.erase(0, at);
        return true;
    }
    bool done() const { return done_; }

private:
    const std::function<bool(const char*, size_t)>& deliver_;
    std::string pending_;
    unsigned long long remaining_ = 0;
    bool skip_crlf_ = false;
    bool done_ = false;
};

Hop FetchHop(const Url& target, bool send_headers, Clock::time_point total_deadline, const HttpOptions& options,
             const Sink& sink, Task* task, HttpReport& report, std::string& error, std::string& location) {
    report.host = target.host;
    report.status = 0;
    report.expected = -1;
    report.system_error = 0;

    Stream stream(task, report);
    error = stream.Open(target, Earliest(total_deadline, After(options.connect_timeout_ms)));
    if (!error.empty()) return Hop::kFailed;
    std::string request = "GET " + target.target + " HTTP/1.1\r\nHost: " + target.Authority() +
                          "\r\nUser-Agent: " + options.user_agent +
                          "\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n";
    if (send_headers)
        for (const HttpHeader& header : options.headers) request += header.name + ": " + header.value + "\r\n";
    request += "\r\n";
    error = stream.Write(request, Earliest(total_deadline, After(options.connect_timeout_ms)));
    if (!error.empty()) return Hop::kFailed;

    std::string head;
    std::string body;
    char buffer[1 << 16];
    for (;;) {
        const ssize_t n = stream.Read(buffer, sizeof(buffer), Earliest(total_deadline, After(options.receive_timeout_ms)),
                                      error, kUnreachable);
        if (n < 0) return Hop::kFailed;
        if (n == 0) {
            report.transient = true;
            error = kUnreachable;
            return Hop::kFailed;
        }
        head.append(buffer, size_t(n));
        if (const size_t end = head.find("\r\n\r\n"); end != std::string::npos) {
            body = head.substr(end + 4);
            head.resize(end + 2);
            break;
        }
        if (head.size() > kMaxHeaderBytes) {
            error = kTooMuch;
            return Hop::kFailed;
        }
    }
    if (head.rfind("HTTP/1.", 0) != 0 || head.size() < 12) {
        error = kUnreachable;
        return Hop::kFailed;
    }
    report.status = std::atoi(head.c_str() + 9);
    head.insert(0, "\r\n");
    if (IsRedirectStatus(report.status)) {
        location = HeaderValue(head, "location");
        if (location.empty()) {
            error = StatusError(report);
            return Hop::kFailed;
        }
        return Hop::kRedirect;
    }
    if (report.status != 200) {
        error = StatusError(report);
        return Hop::kFailed;
    }
    const bool chunked = Lower(HeaderValue(head, "transfer-encoding")).find("chunked") != std::string::npos;
    if (const std::string length = HeaderValue(head, "content-length"); !chunked && !length.empty()) {
        char* end = nullptr;
        const long long value = std::strtoll(length.c_str(), &end, 10);
        if (end != length.c_str() && value >= 0) report.expected = value;
    }
    if (options.max_bytes > 0 && report.expected > options.max_bytes) {
        error = kTooMuch;
        return Hop::kFailed;
    }

    const std::function<bool(const char*, size_t)> deliver = [&](const char* data, size_t size) {
        if (report.expected >= 0) size = size_t(std::min<long long>((long long)size, report.expected - report.bytes));
        if (!size) return true;
        if (options.max_bytes > 0 && report.bytes + (long long)size > options.max_bytes) {
            error = kTooMuch;
            return false;
        }
        if (!sink(data, size)) {
            error = kNotSaved;
            return false;
        }
        report.bytes += (long long)size;
        if (task) task->Progress(report.bytes, options.progress_total > 0 ? options.progress_total : report.expected);
        return true;
    };
    Chunked decoder(deliver);
    const auto feed = [&](const char* data, size_t size) {
        if (!chunked) return deliver(data, size);
        bool bad = false;
        if (decoder.Feed(data, size, bad)) return true;
        if (bad) {
            report.interrupted = true;
            report.transient = true;
            error = kInterrupted;
        }
        return false;
    };
    const auto complete = [&] {
        return chunked ? decoder.done() : report.expected >= 0 && report.bytes >= report.expected;
    };
    if (!body.empty() && !feed(body.data(), body.size())) return Hop::kFailed;
    while (!complete()) {
        const ssize_t n = stream.Read(buffer, sizeof(buffer), Earliest(total_deadline, After(options.receive_timeout_ms)),
                                      error, kInterrupted);
        if (n < 0) return Hop::kFailed;
        if (n == 0) {
            if (!chunked && report.expected < 0) return Hop::kDone;
            report.interrupted = true;
            report.transient = true;
            error = kInterrupted;
            return Hop::kFailed;
        }
        if (!feed(buffer, size_t(n))) return Hop::kFailed;
    }
    return Hop::kDone;
}

std::string Transfer(const std::string& url, const Sink& sink, Task* task, const HttpOptions& options) {
    HttpReport local;
    HttpReport& report = options.report ? *options.report : local;
    report = HttpReport{};
    if (!ValidOptions(options)) return "The request headers are not valid.";
    Url first;
    if (!ParseUrl(url, first)) return kBadAddress;
    report.host = first.host;

    const auto started = Clock::now();
    const Clock::time_point deadline = options.total_timeout_ms > 0
                                           ? started + std::chrono::milliseconds(options.total_timeout_ms)
                                           : Clock::time_point::max();
    Url current = first;
    std::string error;
    for (;;) {
        if (options.allow_url && !options.allow_url(current.Origin() + current.target)) {
            error = kNotAllowed;
            break;
        }
        std::string location;
        const Hop hop = FetchHop(current, current.SameOrigin(first), deadline, options, sink, task, report, error, location);
        if (hop == Hop::kDone) {
            error.clear();
            break;
        }
        if (hop == Hop::kFailed) break;
        if (report.redirects >= options.max_redirects) {
            error = kTooManyRedirects;
            break;
        }
        Url next;
        if (!ParseUrl(ResolveLocation(current, location), next)) {
            error = kBadAddress;
            break;
        }
        if (current.Secure() && !next.Secure()) {
            error = kInsecureRedirect;
            break;
        }
        ++report.redirects;
        LogResult(options, report, "redirect", started);
        current = std::move(next);
    }
    LogResult(options, report, error.empty() ? "done" : "failed", started);
    return error;
}

} // namespace

std::string HttpGet(const std::string& url, std::string& out, Task* task, const HttpOptions& options) {
    out.clear();
    std::string error = Transfer(url, [&out](const char* data, size_t size) { return out.append(data, size), true; },
                                 task, options);
    if (!error.empty()) out.clear();
    return error;
}

std::string DownloadFile(Task& task, const std::string& url, const std::string& utf8_path, const HttpOptions& options) {
    const std::string part = utf8_path + ".part";
    const std::string write_error = "Cannot write " + utf8_path + ".";
    FILE* file = std::fopen(part.c_str(), "wb");
    if (!file) return write_error;
    bool write_failed = false;
    std::string error = Transfer(url,
                                 [&](const char* data, size_t size) {
                                     write_failed = std::fwrite(data, 1, size, file) != size;
                                     return !write_failed;
                                 },
                                 &task, options);
    const bool closed = std::fclose(file) == 0;
    if (write_failed || (error.empty() && !closed)) error = write_error;
    std::error_code ec;
    if (error.empty()) {
        std::filesystem::rename(part, utf8_path, ec);
        if (ec) error = write_error;
    }
    if (!error.empty()) std::filesystem::remove(part, ec);
    return error;
}

} // namespace trg
