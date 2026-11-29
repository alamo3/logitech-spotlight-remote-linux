// spotlightd: user-space daemon for the Logitech Spotlight presentation remote.
//
// Owns the receiver's HID++ channel, diverts the controls that have no native
// HID behaviour, re-injects them through uinput and publishes events on a
// control socket (see ipc.hpp).

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <signal.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <unistd.h>

#include "config.hpp"
#include "discovery.hpp"
#include "hidpp.hpp"
#include "ipc.hpp"
#include "mapper.hpp"
#include "spotlight.hpp"
#include "uinput.hpp"

using namespace spotlight;

namespace {

bool g_verbose = false;

void log(const std::string &message) { std::fprintf(stderr, "%s\n", message.c_str()); }
void debug(const std::string &message) {
    if (g_verbose)
        log(message);
}

std::string json_string(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c >= 0x20 && c < 0x7F) {
            out += static_cast<char>(c);
        } else {
            out += '?';
        }
    }
    return out + "\"";
}

std::string control_name(uint16_t c) {
    switch (c) {
    case cid::kPointer: return "pointer";
    case cid::kNext: return "next";
    case cid::kBack: return "back";
    case cid::kDoubleClick: return "double_click";
    default: return "unknown";
    }
}

constexpr int kTickSeconds = 2;        // offline: ping interval
constexpr int kVerifyEveryTicks = 5;   // online: check diversion every 10 s
constexpr int kNoReceiverTicks = 5;    // --exit-on-unplug: give up after 10 s without one

class Daemon {
public:
    Daemon(Config config, std::string config_path, bool exit_on_unplug)
        : config_(std::move(config)), config_path_(std::move(config_path)),
          exit_on_unplug_(exit_on_unplug), epoll_(make_epoll()),
          ipc_(epoll_, [this](const std::string &c) { return command(c); }),
          mapper_(config_, uinput_) {
        build_wanted();

        sigset_t mask;
        sigemptyset(&mask);
        sigaddset(&mask, SIGINT);
        sigaddset(&mask, SIGTERM);
        sigprocmask(SIG_BLOCK, &mask, nullptr);
        signal_fd_ = ::signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
        timer_fd_ = ::timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
        inotify_fd_ = ::inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
        if (signal_fd_ < 0 || timer_fd_ < 0 || inotify_fd_ < 0)
            throw std::system_error(errno, std::generic_category(), "daemon setup");
        ::inotify_add_watch(inotify_fd_, "/dev", IN_CREATE | IN_DELETE);
        for (int fd : {signal_fd_, timer_fd_, inotify_fd_})
            watch(fd);
        arm_timer(1);  // first tick right away
    }

    ~Daemon() {
        for (int fd : {signal_fd_, timer_fd_, inotify_fd_, epoll_})
            if (fd >= 0)
                ::close(fd);
    }

    int run() {
        log("spotlightd " SPOTLIGHTD_VERSION ": control socket " + Ipc::socket_path());
        while (running_) {
            epoll_event events[16];
            int n = ::epoll_wait(epoll_, events, 16, -1);
            if (n < 0 && errno != EINTR)
                throw std::system_error(errno, std::generic_category(), "epoll_wait");
            for (int i = 0; i < n; ++i) {
                int fd = events[i].data.fd;
                if (fd == signal_fd_) {
                    running_ = false;
                } else if (fd == timer_fd_) {
                    uint64_t expirations;
                    (void)!::read(timer_fd_, &expirations, sizeof expirations);
                    tick();
                } else if (fd == inotify_fd_) {
                    on_dev_change();
                } else if (transport_ && fd == transport_->fd()) {
                    on_device_readable();
                } else if (ipc_.owns(fd)) {
                    ipc_.on_ready(fd);
                }
            }
        }
        release_diverts();
        log("spotlightd: stopped");
        return 0;
    }

private:
    static int make_epoll() {
        int fd = ::epoll_create1(EPOLL_CLOEXEC);
        if (fd < 0)
            throw std::system_error(errno, std::generic_category(), "epoll_create1");
        return fd;
    }

    // Which controls to divert follows from the configuration.
    void build_wanted() {
        wanted_ = {{cid::kDoubleClick, kDivert}, {cid::kPointer, kDivert | kRawXY}};
        if (config_.hold_next != HoldAction::None)
            wanted_.push_back({cid::kNext, kDivert | kRawXY});
        if (config_.hold_back != HoldAction::None)
            wanted_.push_back({cid::kBack, kDivert | kRawXY});
    }

    // Re-read the configuration file and bring the remote in line with it.
    size_t reload() {
        Config fresh;
        const auto problems = fresh.load(config_path_);
        for (const auto &problem : problems)
            log("config: " + problem);
        const auto before = wanted_;
        config_ = fresh;          // the mapper keeps a reference to config_
        build_wanted();
        mapper_.reset();
        if (online_)
            guarded([&] {
                for (auto [control, settings] : before) {
                    (void)settings;
                    bool still = false;
                    for (auto [kept, s] : wanted_)
                        still |= kept == control && (void(s), true);
                    if (!still)
                        device_->set_reporting(control, 0);
                }
                apply_diverts();
            });
        log("configuration reloaded");
        return problems.size();
    }

    void watch(int fd) {
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = fd;
        ::epoll_ctl(epoll_, EPOLL_CTL_ADD, fd, &ev);
    }

    void arm_timer(long first_ms) {
        itimerspec spec{};
        spec.it_value.tv_sec = first_ms / 1000;
        spec.it_value.tv_nsec = (first_ms % 1000) * 1000000L;
        spec.it_interval.tv_sec = kTickSeconds;
        ::timerfd_settime(timer_fd_, 0, &spec, nullptr);
    }

    // Run device I/O. An error reply means the remote went away (asleep or out
    // of range); an I/O error means the receiver was unplugged.
    template <class F> void guarded(F &&f) {
        try {
            f();
        } catch (const hidpp::Error &e) {
            go_offline(e.what());
        } catch (const std::system_error &e) {
            close_transport(e.what());
        }
    }

    // -- receiver lifecycle -------------------------------------------

    void on_dev_change() {
        alignas(inotify_event) char buf[4096];
        bool relevant = false;
        for (ssize_t n; (n = ::read(inotify_fd_, buf, sizeof buf)) > 0;)
            for (char *p = buf; p < buf + n;) {
                auto *ev = reinterpret_cast<inotify_event *>(p);
                relevant |= ev->len && std::strncmp(ev->name, "hidraw", 6) == 0;
                p += sizeof(inotify_event) + ev->len;
            }
        // give udev a moment to apply permissions to a new node
        if (relevant)
            arm_timer(300);
    }

    void open_transport() {
        auto node = find_hidpp_node();
        if (!node)
            return;
        try {
            transport_ = std::make_unique<hidpp::Transport>(*node);
        } catch (const std::system_error &e) {
            if (!open_failure_logged_)
                log(std::string("cannot open receiver: ") + e.what() +
                    (e.code().value() == EACCES ? " (install udev/70-spotlight.rules)" : ""));
            open_failure_logged_ = true;
            return;
        }
        open_failure_logged_ = false;
        device_ = std::make_unique<Spotlight>(*transport_);
        watch(transport_->fd());
        log("receiver found at " + *node + "; waiting for the remote");
    }

    void close_transport(const std::string &why) {
        if (!transport_)
            return;
        go_offline(why);
        ::epoll_ctl(epoll_, EPOLL_CTL_DEL, transport_->fd(), nullptr);
        device_.reset();
        transport_.reset();
        log("receiver closed: " + why);
        if (exit_on_unplug_) {
            log("receiver removed; exiting (--exit-on-unplug)");
            running_ = false;
        }
    }

    // -- remote lifecycle ---------------------------------------------

    void tick() {
        if (!transport_)
            open_transport();
        if (!transport_) {
            if (exit_on_unplug_ && ++ticks_without_receiver_ >= kNoReceiverTicks) {
                log("no receiver found; exiting (--exit-on-unplug)");
                running_ = false;
            }
            return;
        }
        ticks_without_receiver_ = 0;
        guarded([&] {
            if (!online_) {
                if (device_->ping())
                    go_online();
            } else if (++ticks_ % kVerifyEveryTicks == 0) {
                // Diversions are volatile; make sure they are still in place.
                auto flags = device_->reporting(cid::kDoubleClick);
                if (!flags) {
                    go_offline("no reply");
                } else if (!(*flags & kDivert)) {
                    log("diversion was lost; re-applying");
                    apply_diverts();
                }
            }
        });
    }

    void go_online() {
        device_->prime();
        name_ = device_->name();
        if (auto battery = device_->battery())
            battery_ = *battery;
        apply_diverts();
        online_ = true;
        ticks_ = 0;
        log("remote online: " + name_ + ", battery " + std::to_string(battery_.percent) + "%");
        ipc_.broadcast("{\"event\":\"online\"," + status_fields() + "}");
    }

    void go_offline(const std::string &why) {
        if (!online_)
            return;
        online_ = false;
        if (device_)
            device_->decoder.reset();
        mapper_.reset();
        log("remote offline: " + why);
        ipc_.broadcast("{\"event\":\"offline\"}");
    }

    void apply_diverts() {
        device_->decoder.reset();
        for (auto [control, settings] : wanted_) {
            auto readback = device_->set_reporting(control, settings);
            if (!readback || *readback != settings)
                log("warning: could not divert " + control_name(control));
            else
                debug("diverted " + control_name(control));
        }
    }

    void release_diverts() {
        if (!online_)
            return;
        for (auto [control, settings] : wanted_) {
            (void)settings;
            try {
                device_->set_reporting(control, 0);
            } catch (const std::exception &) {
                // best effort: the setting is volatile anyway
            }
        }
    }

    // -- events -------------------------------------------------------

    void on_device_readable() {
        guarded([&] {
            auto frames = transport_->drain();
            if (!online_) {
                // any traffic while we think the remote is asleep: check now
                if (!frames.empty() && device_->ping())
                    go_online();
                return;
            }
            for (const auto &frame : frames)
                for (const auto &event : device_->decoder.decode(frame))
                    dispatch(event);
        });
    }

    void dispatch(const Event &event) {
        mapper_.handle(event);
        switch (event.kind) {
        case EventKind::DoubleClick:
            ipc_.broadcast("{\"event\":\"double_click\"}");
            break;
        case EventKind::HoldStart:
        case EventKind::HoldEnd:
            ipc_.broadcast(std::string("{\"event\":\"") +
                           (event.kind == EventKind::HoldStart ? "hold_start" : "hold_end") +
                           "\",\"control\":\"" + control_name(event.cid) + "\"}");
            break;
        case EventKind::HoldMove:
            if (ipc_.has_subscribers())  // ~100 Hz: skip the formatting when unused
                ipc_.broadcast("{\"event\":\"hold_move\",\"control\":\"" +
                               control_name(event.cid) + "\",\"dx\":" +
                               std::to_string(event.dx) + ",\"dy\":" +
                               std::to_string(event.dy) + "}");
            break;
        case EventKind::Battery:
            battery_ = event.battery;
            ipc_.broadcast("{\"event\":\"battery\",\"percent\":" +
                           std::to_string(battery_.percent) + "}");
            break;
        case EventKind::Reconnect:
            log("remote reconnected; re-applying diversions");
            apply_diverts();
            break;
        }
    }

    // -- control socket -----------------------------------------------

    std::string status_fields() const {
        return "\"receiver\":" + std::string(transport_ ? "true" : "false") +
               ",\"online\":" + (online_ ? "true" : "false") + ",\"name\":" +
               json_string(name_) + ",\"battery\":" + std::to_string(battery_.percent) +
               ",\"battery_status\":" + std::to_string(battery_.status);
    }

    std::string command(const std::string &line) {
        std::istringstream in(line);
        std::string verb;
        in >> verb;
        if (verb == "status")
            return "{\"ok\":true," + status_fields() + "}";
        if (verb == "reload")
            return "{\"ok\":true,\"problems\":" + std::to_string(reload()) + "}";
        if (verb == "vibrate") {
            int length = 3, intensity = 128;
            in >> length >> intensity;
            if (!online_)
                return "{\"ok\":false,\"error\":\"remote is offline\"}";
            bool ok = false;
            std::string error = "no reply";
            try {
                ok = device_->vibrate(length, intensity);
            } catch (const hidpp::Error &e) {
                error = e.what();
            } catch (const std::system_error &e) {
                error = e.what();
                close_transport(e.what());
            }
            return ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":" + json_string(error) + "}";
        }
        return "{\"ok\":false,\"error\":\"unknown command\"}";
    }

    Config config_;
    std::string config_path_;
    bool exit_on_unplug_;
    bool running_ = true;
    int ticks_without_receiver_ = 0;
    int epoll_;
    int signal_fd_ = -1, timer_fd_ = -1, inotify_fd_ = -1;
    Ipc ipc_;
    UInput uinput_;
    Mapper mapper_;
    std::vector<std::pair<uint16_t, uint8_t>> wanted_;

    std::unique_ptr<hidpp::Transport> transport_;
    std::unique_ptr<Spotlight> device_;
    bool online_ = false;
    bool open_failure_logged_ = false;
    int ticks_ = 0;
    std::string name_;
    Battery battery_;
};

// `spotlightd ctl <command...>`: talk to a running daemon.
int ctl(int argc, char **argv) {
    std::string command;
    for (int i = 0; i < argc; ++i)
        command += (i ? " " : "") + std::string(argv[i]);
    const bool monitor = command == "monitor";
    if (command.empty()) {
        std::fprintf(stderr, "usage: spotlightd ctl status | reload | vibrate [length] [intensity] | monitor\n");
        return 2;
    }
    std::string path = Ipc::socket_path();
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof addr.sun_path - 1);
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || ::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr) < 0) {
        std::fprintf(stderr, "spotlightd is not running (%s)\n", path.c_str());
        return 1;
    }
    std::string line = (monitor ? "subscribe" : command) + "\n";
    if (::send(fd, line.data(), line.size(), MSG_NOSIGNAL) < 0)
        return 1;
    char buf[1024];
    for (ssize_t n; (n = ::recv(fd, buf, sizeof buf, 0)) > 0;) {
        std::fwrite(buf, 1, static_cast<size_t>(n), stdout);
        std::fflush(stdout);
        if (!monitor && std::memchr(buf, '\n', static_cast<size_t>(n)))
            break;
    }
    ::close(fd);
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    std::string config_path = Config::default_path();
    bool exit_on_unplug = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "ctl")
            return ctl(argc - i - 1, argv + i + 1);
        if (arg == "--verbose" || arg == "-v") {
            g_verbose = true;
        } else if (arg == "--exit-on-unplug") {
            exit_on_unplug = true;
        } else if (arg == "--config" && i + 1 < argc) {
            config_path = argv[++i];
        } else if (arg == "--version") {
            std::puts("spotlightd " SPOTLIGHTD_VERSION);
            return 0;
        } else {
            std::fprintf(stderr,
                         "usage: spotlightd [--config PATH] [--verbose] [--exit-on-unplug]\n"
                         "       spotlightd ctl status | reload | vibrate [length] [intensity] | monitor\n");
            return arg == "--help" || arg == "-h" ? 0 : 2;
        }
    }

    Config config;
    for (const auto &problem : config.load(config_path))
        log("config: " + problem);

    try {
        return Daemon(std::move(config), config_path, exit_on_unplug).run();
    } catch (const std::system_error &e) {
        log(std::string("fatal: ") + e.what() +
            (e.code().value() == EACCES ? " (install udev/70-spotlight.rules)" : ""));
    } catch (const std::exception &e) {
        log(std::string("fatal: ") + e.what());
    }
    return 1;
}
