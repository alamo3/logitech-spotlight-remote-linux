// HID++ 2.0 request/notification transport over one hidraw node.
#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace hidpp {

using Frame = std::vector<uint8_t>;

inline constexpr uint8_t kReportShort = 0x10;  // 7 bytes
inline constexpr uint8_t kReportLong = 0x11;   // 20 bytes

// An error reply from the device (sub id 0xFF) or the receiver (0x8F).
struct Error : std::runtime_error {
    Error(int feature_index, int function, int code);
    int feature_index, function, code;
};

class Transport {
public:
    explicit Transport(const std::string &path);  // throws std::system_error
    ~Transport();
    Transport(const Transport &) = delete;
    Transport &operator=(const Transport &) = delete;

    int fd() const { return fd_; }
    const std::string &path() const { return path_; }

    // Send one request and wait for its reply. Returns the reply parameters
    // (everything after the 4-byte header), or nullopt on timeout. Throws
    // Error on an error reply and std::system_error when the node is gone.
    // Notifications that arrive meanwhile are queued for drain().
    std::optional<Frame> request(uint8_t device, uint8_t feature_index, uint8_t function,
                                 const Frame &params = {}, int timeout_ms = 600,
                                 bool force_long = false);

    // Everything queued plus everything readable right now (never blocks).
    // Only notification frames (software id 0) are returned, whole.
    std::vector<Frame> drain();

private:
    bool read_frame(Frame &out);  // false on EAGAIN

    std::string path_;
    int fd_ = -1;
    // Rotated per request (1..15) so a late reply to an earlier request can
    // never match the current one; 0 is reserved for notifications.
    uint8_t swid_ = 0;
    std::vector<Frame> pending_;
};

}  // namespace hidpp
