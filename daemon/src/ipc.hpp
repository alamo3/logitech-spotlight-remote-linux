// Line-based control socket at $XDG_RUNTIME_DIR/spotlightd.sock.
//
// A client sends one command per line and gets one JSON line back. After
// "subscribe" it also receives every event as a JSON line; this is the channel
// the on-screen overlay will use.
#pragma once

#include <functional>
#include <map>
#include <string>

namespace spotlight {

class Ipc {
public:
    using Handler = std::function<std::string(const std::string &command)>;

    static std::string socket_path();

    // Throws std::system_error; throws std::runtime_error when another
    // instance already owns the socket.
    Ipc(int epoll_fd, Handler handler);
    ~Ipc();
    Ipc(const Ipc &) = delete;
    Ipc &operator=(const Ipc &) = delete;

    bool owns(int fd) const { return fd == listen_fd_ || clients_.count(fd); }
    void on_ready(int fd);
    void broadcast(const std::string &json_line);  // to subscribers only
    bool has_subscribers() const;

private:
    struct Client {
        std::string buffer;
        bool subscribed = false;
    };
    void drop(int fd);
    bool send_line(int fd, const std::string &line);

    int epoll_fd_;
    Handler handler_;
    int listen_fd_ = -1;
    std::string path_;
    std::map<int, Client> clients_;
};

}  // namespace spotlight
