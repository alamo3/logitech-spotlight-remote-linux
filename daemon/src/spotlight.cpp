#include "spotlight.hpp"

#include <algorithm>

namespace spotlight {

using hidpp::Frame;

std::vector<Event> Decoder::decode(const Frame &f) {
    std::vector<Event> out;
    if (f.size() < 4 || f[1] != device || (f[3] & 0x0F) != 0)
        return out;
    const uint8_t index = f[2], function = f[3] >> 4;
    const size_t n = f.size() - 4;
    const uint8_t *p = f.data() + 4;
    auto be16 = [&](size_t i) { return static_cast<uint16_t>((p[i] << 8) | p[i + 1]); };

    if (index == 0)
        return out;
    if (index == wireless_index) {
        // The device (re)connected and has forgotten volatile state.
        out.push_back({EventKind::Reconnect});
    } else if (index == battery_index) {
        if (function == 0 && n >= 3) {
            Event e{EventKind::Battery};
            e.battery = {p[0], p[1], p[2]};
            out.push_back(e);
        }
    } else if (index == controls_index) {
        if (function == 0) {
            // divertedButtonsEvent: up to four CIDs currently held.
            std::set<uint16_t> pressed;
            for (size_t i = 0; i + 1 < std::min<size_t>(n, 8); i += 2)
                if (uint16_t c = be16(i))
                    pressed.insert(c);
            for (uint16_t c : held_)
                if (!pressed.count(c) && c != cid::kDoubleClick)
                    out.push_back({EventKind::HoldEnd, c});
            for (uint16_t c : pressed)
                if (!held_.count(c))
                    out.push_back({c == cid::kDoubleClick ? EventKind::DoubleClick
                                                          : EventKind::HoldStart, c});
            held_ = std::move(pressed);
        } else if (function == 1 && n >= 4) {
            // divertedRawXYEvent: int16 big-endian deltas.
            Event e{EventKind::HoldMove};
            e.dx = static_cast<int16_t>(be16(0));
            e.dy = static_cast<int16_t>(be16(2));
            for (uint16_t c : held_)
                if (c != cid::kDoubleClick) {
                    e.cid = c;
                    break;
                }
            out.push_back(e);
        }
    }
    return out;
}

Spotlight::Spotlight(hidpp::Transport &transport, uint8_t device)
    : t_(transport), device_(device) {
    decoder.device = device;
}

bool Spotlight::ping(int timeout_ms) {
    try {
        return t_.request(device_, 0x00, 0x01, {0x00, 0x00, 0x5A}, timeout_ms).has_value();
    } catch (const hidpp::Error &) {
        return false;  // receiver: device unreachable
    }
}

uint8_t Spotlight::feature_index(uint16_t feature) {
    if (auto it = features_.find(feature); it != features_.end())
        return it->second;
    auto reply = t_.request(device_, 0x00, 0x00,
                            {static_cast<uint8_t>(feature >> 8), static_cast<uint8_t>(feature), 0});
    uint8_t index = reply && !reply->empty() ? (*reply)[0] : 0;
    if (index)
        features_[feature] = index;
    return index;
}

void Spotlight::prime() {
    decoder.controls_index = feature_index(feature::kReprogControls);
    decoder.wireless_index = feature_index(feature::kWirelessStatus);
    decoder.battery_index = feature_index(feature::kBattery);
}

std::string Spotlight::name() {
    uint8_t index = feature_index(feature::kDeviceName);
    std::string out;
    while (index && out.size() < 64) {
        auto reply = t_.request(device_, index, 0x01, {static_cast<uint8_t>(out.size()), 0, 0});
        if (!reply)
            break;
        size_t before = out.size();
        for (uint8_t c : *reply) {
            if (!c)
                break;
            out.push_back(static_cast<char>(c));
        }
        if (out.size() - before < 16)
            break;
    }
    return out;
}

std::optional<Battery> Spotlight::battery() {
    uint8_t index = feature_index(feature::kBattery);
    if (!index)
        return std::nullopt;
    auto reply = t_.request(device_, index, 0x00);
    if (!reply || reply->size() < 3)
        return std::nullopt;
    return Battery{(*reply)[0], (*reply)[1], (*reply)[2]};
}

bool Spotlight::vibrate(int length, int intensity) {
    uint8_t index = feature_index(feature::kPresenterControl);
    if (!index)
        return false;
    Frame params{static_cast<uint8_t>(std::clamp(length, 0, 10)), 0xE8,
                 static_cast<uint8_t>(std::clamp(intensity, 0, 255))};
    return t_.request(device_, index, 0x01, params).has_value();
}

std::optional<uint8_t> Spotlight::reporting(uint16_t c) {
    uint8_t index = feature_index(feature::kReprogControls);
    if (!index)
        return std::nullopt;
    auto reply = t_.request(device_, index, 0x02,
                            {static_cast<uint8_t>(c >> 8), static_cast<uint8_t>(c), 0});
    if (!reply || reply->size() < 3)
        return std::nullopt;
    return (*reply)[2];
}

std::optional<uint8_t> Spotlight::set_reporting(uint16_t c, uint8_t settings) {
    uint8_t index = feature_index(feature::kReprogControls);
    if (!index)
        return std::nullopt;
    // 0x02 and 0x20 are the valid bits for divert and raw X/Y; a setting whose
    // valid bit is clear would be left unchanged by the device.
    uint8_t value = static_cast<uint8_t>((settings & (kDivert | kRawXY)) | 0x22);
    if (!t_.request(device_, index, 0x03,
                    {static_cast<uint8_t>(c >> 8), static_cast<uint8_t>(c), value}, 600, true))
        return std::nullopt;
    return reporting(c);
}

}  // namespace spotlight
