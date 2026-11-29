#include "hidpp.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <system_error>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace hidpp {

namespace {
[[noreturn]] void fail(const std::string &what, int err = errno) {
    throw std::system_error(err, std::generic_category(), what);
}
bool is_notification(const Frame &f) {
    return f.size() >= 4 && (f[0] == kReportShort || f[0] == kReportLong) &&
           f[2] != 0x8F && f[2] != 0xFF && (f[3] & 0x0F) == 0;
}
}  // namespace

Error::Error(int feature_index_, int function_, int code_)
    : std::runtime_error("HID++ error " + std::to_string(code_) + " (feature index " +
                         std::to_string(feature_index_) + ", function " +
                         std::to_string(function_) + ")"),
      feature_index(feature_index_), function(function_), code(code_) {}

Transport::Transport(const std::string &path) : path_(path) {
    fd_ = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0)
        fail("open " + path);
}

Transport::~Transport() {
    if (fd_ >= 0)
        ::close(fd_);
}

bool Transport::read_frame(Frame &out) {
    uint8_t buf[64];
    for (;;) {
        ssize_t n = ::read(fd_, buf, sizeof buf);
        if (n > 0) {
            out.assign(buf, buf + n);
            return true;
        }
        if (n == 0)
            fail("read " + path_, ENODEV);
        if (errno == EINTR)
            continue;
        if (errno == EAGAIN)
            return false;
        fail("read " + path_);
    }
}

std::optional<Frame> Transport::request(uint8_t device, uint8_t feature_index, uint8_t function,
                                        const Frame &params, int timeout_ms, bool force_long) {
    swid_ = swid_ % 15 + 1;
    const uint8_t func_byte = static_cast<uint8_t>((function << 4) | swid_);
    const bool is_long = force_long || params.size() > 3;

    Frame out(is_long ? 20 : 7, 0);
    out[0] = is_long ? kReportLong : kReportShort;
    out[1] = device;
    out[2] = feature_index;
    out[3] = func_byte;
    std::copy_n(params.begin(), std::min(params.size(), out.size() - 4), out.begin() + 4);
    if (::write(fd_, out.data(), out.size()) < 0)
        fail("write " + path_);

    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
        if (left <= 0)
            return std::nullopt;
        pollfd p{fd_, POLLIN, 0};
        int r = ::poll(&p, 1, static_cast<int>(left));
        if (r < 0) {
            if (errno == EINTR)
                continue;
            fail("poll " + path_);
        }
        if (r == 0)
            return std::nullopt;
        if (p.revents & (POLLERR | POLLHUP | POLLNVAL))
            fail("poll " + path_, ENODEV);

        Frame f;
        while (read_frame(f)) {
            if (f.size() < 4 || f[1] != device) {
                continue;
            }
            if (f[2] == 0x8F || f[2] == 0xFF) {
                if (f.size() >= 6 && f[3] == feature_index && f[4] == func_byte)
                    throw Error(feature_index, function, f[5]);
                continue;
            }
            if (f[2] == feature_index && f[3] == func_byte)
                return Frame(f.begin() + 4, f.end());
            if (is_notification(f))
                pending_.push_back(f);
        }
    }
}

std::vector<Frame> Transport::drain() {
    Frame f;
    while (read_frame(f))
        if (is_notification(f))
            pending_.push_back(f);
    std::vector<Frame> out;
    out.swap(pending_);
    return out;
}

}  // namespace hidpp
