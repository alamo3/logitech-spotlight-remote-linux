// Logitech Spotlight device layer. Wire formats and the evidence for them are
// in docs/reverse-engineering-notes.md.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "hidpp.hpp"

namespace spotlight {

namespace feature {
inline constexpr uint16_t kDeviceName = 0x0005;
inline constexpr uint16_t kBattery = 0x1000;
inline constexpr uint16_t kPresenterControl = 0x1A00;
inline constexpr uint16_t kReprogControls = 0x1B04;
inline constexpr uint16_t kWirelessStatus = 0x1D4B;
}  // namespace feature

namespace cid {
inline constexpr uint16_t kPointer = 0x00D8;      // HOLD of the main button
inline constexpr uint16_t kDoubleClick = 0x00DF;
inline constexpr uint16_t kNext = 0x00DA;         // HOLD of Next
inline constexpr uint16_t kBack = 0x00DC;         // HOLD of Back
}  // namespace cid

// setCidReporting settings; the matching valid bits are added on the wire.
inline constexpr uint8_t kDivert = 0x01;
inline constexpr uint8_t kRawXY = 0x10;

struct Battery {
    int percent = -1, next_percent = -1, status = -1;
};

enum class EventKind { DoubleClick, HoldStart, HoldEnd, HoldMove, Battery, Reconnect };

struct Event {
    EventKind kind;
    uint16_t cid = 0;   // control involved (HoldMove: the control being held)
    int dx = 0, dy = 0;
    Battery battery{};
};

// Pure notification decoder: no I/O, so captures can be replayed through it.
class Decoder {
public:
    uint8_t device = 1;
    uint8_t controls_index = 0, wireless_index = 0, battery_index = 0;

    std::vector<Event> decode(const hidpp::Frame &frame);
    void reset() { held_.clear(); }
    const std::set<uint16_t> &held() const { return held_; }

private:
    std::set<uint16_t> held_;
};

class Spotlight {
public:
    explicit Spotlight(hidpp::Transport &transport, uint8_t device = 1);

    bool ping(int timeout_ms = 150);           // false when asleep / unreachable
    void prime();                              // resolve indexes the decoder needs
    uint8_t feature_index(uint16_t feature);   // 0 when unsupported; cached
    std::string name();
    std::optional<Battery> battery();
    bool vibrate(int length, int intensity);   // length 0..10, intensity 25..255

    std::optional<uint8_t> reporting(uint16_t cid);
    // Set divert / raw X/Y for one control (absent settings are switched off).
    // Returns the read-back.
    std::optional<uint8_t> set_reporting(uint16_t cid, uint8_t settings);

    Decoder decoder;

private:
    hidpp::Transport &t_;
    uint8_t device_;
    std::map<uint16_t, uint8_t> features_;
};

}  // namespace spotlight
