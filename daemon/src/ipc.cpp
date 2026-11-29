#include "ipc.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <system_error>
#include <vector>

#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace spotlight {

namespace {
[[noreturn]] void fail(const char *what) {
    throw std::system_error(errno, std::generic_category(), what);
}
sockaddr_un address(const std::string &path) {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof addr.sun_path)
        throw std::runtime_error("socket path too long: " + path);
    std::strcpy(addr.sun_path, path.c_str());
    return addr;
}
}  // namespace

std::string Ipc::socket_path() {
    const char *dir = std::getenv("XDG_RUNTIME_DIR");
    return std::string(dir && *dir ? dir : "/tmp") + "/spotlightd.sock";
}

Ipc::Ipc(int epoll_fd, Handler handler)
    : epoll_fd_(epoll_fd), handler_(std::move(handler)), path_(socket_path()) {
    sockaddr_un addr = address(path_);

    // A stale socket file is fine to replace; a live one is another instance.
    int probe = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (probe < 0)
        fail("socket");
    bool live = ::connect(probe, reinterpret_cast<sockaddr *>(&addr), sizeof addr) == 0;
    ::close(probe);
    if (live)
        throw std::runtime_error("spotlightd is already running (" + path_ + ")");
    ::unlink(path_.c_str());

    listen_fd_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (listen_fd_ < 0)
        fail("socket");
    if (::bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof addr) < 0 ||
        ::listen(listen_fd_, 8) < 0) {
        int err = errno;
        ::close(listen_fd_);
        errno = err;
        fail("bind control socket");
    }
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = listen_fd_;
    ::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, listen_fd_, &ev);
}

Ipc::~Ipc() {
    while (!clients_.empty())
        drop(clients_.begin()->first);
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        ::unlink(path_.c_str());
    }
}

void Ipc::drop(int fd) {
    ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
    ::close(fd);
    clients_.erase(fd);
}

bool Ipc::send_line(int fd, const std::string &line) {
    std::string out = line + "\n";
    // A client that cannot keep up is disconnected rather than buffered for.
    return ::send(fd, out.data(), out.size(), MSG_NOSIGNAL | MSG_DONTWAIT) ==
           static_cast<ssize_t>(out.size());
}

void Ipc::on_ready(int fd) {
    if (fd == listen_fd_) {
        int client = ::accept4(listen_fd_, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (client < 0)
            return;
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = client;
        ::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, client, &ev);
        clients_[client];
        return;
    }
    char buf[512];
    ssize_t n = ::recv(fd, buf, sizeof buf, 0);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
        drop(fd);
        return;
    }
    if (n < 0)
        return;
    Client &client = clients_[fd];
    client.buffer.append(buf, static_cast<size_t>(n));
    if (client.buffer.size() > 4096) {
        drop(fd);
        return;
    }
    for (size_t nl; (nl = client.buffer.find('\n')) != std::string::npos;) {
        std::string command = client.buffer.substr(0, nl);
        client.buffer.erase(0, nl + 1);
        std::string reply;
        if (command == "subscribe") {
            client.subscribed = true;
            reply = "{\"ok\":true}";
        } else {
            reply = handler_(command);
        }
        if (!send_line(fd, reply)) {
            drop(fd);
            return;
        }
    }
}

void Ipc::broadcast(const std::string &json_line) {
    std::vector<int> dead;
    for (auto &[fd, client] : clients_)
        if (client.subscribed && !send_line(fd, json_line))
            dead.push_back(fd);
    for (int fd : dead)
        drop(fd);
}

bool Ipc::has_subscribers() const {
    for (const auto &[fd, client] : clients_)
        if (client.subscribed)
            return true;
    return false;
}

}  // namespace spotlight
