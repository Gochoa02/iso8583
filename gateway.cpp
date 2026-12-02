#include "logger.hpp"

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <poll.h>
#include <cerrno>

#include <csignal>
#include <mutex>
#include <string>
#include <thread>

#include <iostream>
#include <cstring>

// Validates and parses addresses in x.x.x.x:port format
bool parse_endpoint(const std::string& input, sockaddr_in& out, std::string& error) {
    const std::size_t colon = input.find(':');
    if (colon == std::string::npos || colon == 0 || colon == input.size() - 1) {
        error = "expected format x.x.x.x:port";
        return false;
    }
    if (input.find(':', colon + 1) != std::string::npos) {
        error = "multiple ':' characters found";
        return false;
    }

    const std::string ip_part = input.substr(0, colon);
    const std::string port_part = input.substr(colon + 1);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    if (::inet_pton(AF_INET, ip_part.c_str(), &addr.sin_addr) != 1) {
        error = "invalid IPv4 address '" + ip_part + "'";
        return false;
    }

    for (unsigned char ch : port_part) {
        if (ch < '0' || ch > '9') {
            error = "port must contain only digits";
            return false;
        }
    }

    try {
        const unsigned long port = std::stoul(port_part);
        if (port < 1 || port > 65535) {
            error = "port must be in range 1..65535";
            return false;
        }
        addr.sin_port = htons(static_cast<uint16_t>(port));
    } catch (const std::exception&) {
        error = "port out of range";
        return false;
    }

    out = addr;
    return true;
}

// RAII wrapper to ensure file descriptors are never leaked.
class UniqueFd {
public:
    UniqueFd() noexcept = default;

    explicit UniqueFd(int fd) noexcept : fd_(fd) {}

    ~UniqueFd() { reset(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(other.release()) {}
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    int get() const noexcept { return fd_; }

    explicit operator bool() const noexcept { return fd_ >= 0; }

    int release() noexcept {
        int tmp = fd_;
        fd_ = -1;
        return tmp;
    }

    void reset(int new_fd = -1) noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
        }
        fd_ = new_fd;
    }

private:
    int fd_ = -1;
};

namespace {

std::string errno_msg(const std::string& context) {
    return context + ": " + std::strerror(errno);
}

// Allocates a unique session ID safely across threads
unsigned long next_session_id() {
    static unsigned long counter = 0;
    static std::mutex m;
    {
        std::lock_guard<std::mutex> guard(m);  // locks here
        ++counter;
        return counter;
    }                                          // unlocks automatically here
}

bool send_all(int fd, const char* data, size_t len) {
    while (len > 0) {
        ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
        if (n == -1) {
            if (errno == EINTR) continue;  // interrupted: try again
            return false;                  // broken connection
        }
        if (n == 0) {
            return false;
        }
        data += n;
        len  -= static_cast<size_t>(n);
    }
    return true;
}

void handle_client(int client_fd, sockaddr_in auth_addr) {
    // Take RAII ownership of the accepted client socket immediately
    UniqueFd client(client_fd);

    const unsigned long session_id = next_session_id();
    const std::string tag = "[session " + std::to_string(session_id) + "] ";

    Logger::log("INFO", tag + "client connected");

    int upstream = socket(AF_INET, SOCK_STREAM, 0);
    if (upstream == -1) {
        Logger::log("ERROR", tag + errno_msg("failed to create upstream socket"));
        return;
    }
    UniqueFd upstream_fd(upstream);

    if (connect(upstream_fd.get(), reinterpret_cast<sockaddr*>(&auth_addr), sizeof auth_addr) == -1) {
        // the authorizer is unreachable: close both sockets and end this session only
        Logger::log("ERROR", tag + errno_msg("authorizer unreachable"));
        return;
    }

    Logger::log("INFO", tag + "connected to authorizer");

    bool client_open = true;
    bool upstream_open = true;
    char buf[4096];

    while (client_open || upstream_open) {
        pollfd fds[2] = {
            { client_open ? client.get() : -1,        POLLIN, 0 },
            { upstream_open ? upstream_fd.get() : -1, POLLIN, 0 },
        };

        int ready = poll(fds, 2, -1);   // -1 means wait with no timeout
        if (ready == -1) {
            if (errno == EINTR) continue;
            Logger::log("ERROR", tag + errno_msg("poll failed"));
            break;
        }

        // Check fds[0].revents (client -> authorizer)
        if (client_open && (fds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = recv(client.get(), buf, sizeof buf, 0);
            if (n > 0) {
                if (!send_all(upstream_fd.get(), buf, static_cast<size_t>(n))) {
                    Logger::log("ERROR", tag + errno_msg("send to authorizer failed"));
                    break;
                }
            } else if (n == 0) {
                // the peer closed its side
                client_open = false;
                shutdown(upstream_fd.get(), SHUT_WR);
            } else {
                if (errno == EINTR) continue;
                Logger::log("ERROR", tag + errno_msg("recv from client failed"));
                break;
            }
        }

        // Check fds[1].revents (authorizer -> client)
        if (upstream_open && (fds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = recv(upstream_fd.get(), buf, sizeof buf, 0);
            if (n > 0) {
                if (!send_all(client.get(), buf, static_cast<size_t>(n))) {
                    Logger::log("ERROR", tag + errno_msg("send to client failed"));
                    break;
                }
            } else if (n == 0) {
                // the peer closed its side
                upstream_open = false;
                shutdown(client.get(), SHUT_WR);
                break;
            } else {
                if (errno == EINTR) continue;
                Logger::log("ERROR", tag + errno_msg("recv from authorizer failed"));
                break;
            }
        }
    }

    Logger::log("INFO", tag + "session closed");
}

}  // namespace

int main(int argc, char* argv[]) {
    // Usage disclaimer
    if (argc != 3) {
        std::cerr << "Usage: " << (argc > 0 ? argv[0] : "./gateway")
                  << " <listen_ip:port> <authorizer_ip:port>\n"
                  << "Example: ./gateway 0.0.0.0:8500 127.0.0.1:8600\n";
        return 1;
    }

    // Validate addresses
    sockaddr_in listen_addr{};
    sockaddr_in auth_addr{};
    std::string parse_err;

    if (!parse_endpoint(argv[1], listen_addr, parse_err)) {
        std::cerr << "Invalid listen endpoint '" << argv[1] << "': " << parse_err << '\n';
        return 1;
    }
    if (!parse_endpoint(argv[2], auth_addr, parse_err)) {
        std::cerr << "Invalid authorizer endpoint '" << argv[2] << "': " << parse_err << '\n';
        return 1;
    }

    // Prevent broken pipes on disconnected clients from terminating the process
    std::signal(SIGPIPE, SIG_IGN);

    UniqueFd listen_fd(::socket(AF_INET, SOCK_STREAM, 0));
    if (!listen_fd) {
        std::cerr << errno_msg("Failed to create listening socket") << '\n';
        return 1;
    }

    int reuse = 1;
    if (::setsockopt(listen_fd.get(), SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
        std::cerr << errno_msg("Failed to set SO_REUSEADDR") << '\n';
        return 1;
    }

    // Attaches socket to local address and port
    if (::bind(listen_fd.get(), reinterpret_cast<const sockaddr*>(&listen_addr),
               sizeof(listen_addr)) < 0) {
        std::cerr << errno_msg("Failed to bind to " + std::string(argv[1])) << '\n';
        return 1;
    }

    // Marks the socket as passive to accept incoming connections
    if (::listen(listen_fd.get(), SOMAXCONN) < 0) {
        std::cerr << errno_msg("Failed to listen on " + std::string(argv[1])) << '\n';
        return 1;
    }

    Logger::log("INFO", std::string("Listening on ") + argv[1] + " -> " + argv[2]);

    // Accept loop
    while (true) {
        int client_fd = accept(listen_fd.get(), nullptr, nullptr);
        if (client_fd == -1) {
            if (errno == EINTR) continue;
            Logger::log("ERROR", errno_msg("accept failed"));
            continue;
        }

        std::thread worker(handle_client, client_fd, auth_addr);
        worker.detach();
    }

    return 0;
}