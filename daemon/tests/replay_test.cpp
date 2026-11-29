// Replays docs/captures/divert.log (3 clicks, 3 double-clicks, 2 holds with
// motion, recorded from the real remote) through the decoder and mapper.

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <linux/input-event-codes.h>
#include <sstream>
#include <string>
#include <vector>

#include "config.hpp"
#include "mapper.hpp"
#include "spotlight.hpp"

using namespace spotlight;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

struct Recorder : Sink {
    long x = 0, y = 0, wheel_clicks = 0;
    std::vector<std::vector<int>> taps;
    void move(int dx, int dy) override { x += dx; y += dy; }
    void wheel(int clicks) override { wheel_clicks += clicks; }
    void tap(const std::vector<int> &keys) override { taps.push_back(keys); }
};

static std::vector<hidpp::Frame> hidpp_frames(const char *path = CAPTURE_LOG,
                                              const std::string &wanted = "hidraw5") {
    std::vector<hidpp::Frame> out;
    std::ifstream in(path);
    for (std::string line; std::getline(in, line);) {
        std::istringstream fields(line.substr(0, line.find('|')));
        std::string stamp, node, byte;
        fields >> stamp >> node;
        if (line.empty() || line[0] == '#' || node != wanted)
            continue;
        hidpp::Frame frame;
        while (fields >> byte)
            frame.push_back(static_cast<uint8_t>(std::strtoul(byte.c_str(), nullptr, 16)));
        out.push_back(frame);
    }
    return out;
}

static Decoder decoder() {
    Decoder d;
    d.controls_index = 7;
    d.wireless_index = 4;
    d.battery_index = 6;
    return d;
}

int main() {
    const auto frames = hidpp_frames();
    CHECK(frames.size() == 446);

    // Decoder: replies and errors in the capture are ignored, notifications decoded.
    Decoder d = decoder();
    std::vector<Event> events;
    for (const auto &frame : frames)
        for (const auto &event : d.decode(frame))
            events.push_back(event);

    std::string shape;
    long sum_x = 0, sum_y = 0, moves = 0;
    for (const auto &e : events) {
        switch (e.kind) {
        case EventKind::DoubleClick: shape += 'D'; break;
        case EventKind::HoldStart: shape += '<'; CHECK(e.cid == cid::kPointer); break;
        case EventKind::HoldEnd: shape += '>'; CHECK(e.cid == cid::kPointer); break;
        case EventKind::HoldMove:
            ++moves; sum_x += e.dx; sum_y += e.dy;
            CHECK(e.cid == cid::kPointer);
            break;
        default: shape += '?';
        }
    }
    CHECK(shape == "DDD<><>");
    CHECK(moves == 408);
    CHECK(d.held().empty());

    // Mapper: by default a double-click injects nothing (the overlay cycles
    // its mode instead) and hold-move becomes cursor motion.
    Config config;
    {
        Recorder quiet;
        Mapper default_mapper(config, quiet);
        for (const auto &e : events)
            default_mapper.handle(e);
        CHECK(quiet.taps.empty());
    }
    Config keyed;
    keyed.double_click = {KEY_B};
    Recorder sink;
    Mapper mapper(keyed, sink);
    for (const auto &e : events)
        mapper.handle(e);
    CHECK(sink.taps.size() == 3);
    CHECK(!sink.taps.empty() && sink.taps[0] == std::vector<int>{KEY_B});
    CHECK(sink.x == sum_x && sink.y == sum_y);
    CHECK(sink.wheel_clicks == 0);

    // Battery event, as seen live on 2026-11-29.
    auto battery = d.decode({0x11, 0x01, 0x06, 0x00, 0x19, 0x05, 0x00});
    CHECK(battery.size() == 1 && battery[0].kind == EventKind::Battery &&
          battery[0].battery.percent == 25 && battery[0].battery.next_percent == 5);

    // A wireless-status notification asks for diversions to be re-applied.
    auto reconnect = d.decode({0x11, 0x01, 0x04, 0x00, 0x01, 0x01, 0x01});
    CHECK(reconnect.size() == 1 && reconnect[0].kind == EventKind::Reconnect);

    // Hold-Next mapped to scroll: moving up 48 raw units = 2 wheel clicks up.
    Config scroll_config;
    scroll_config.hold_next = HoldAction::Scroll;
    scroll_config.scroll_divisor = 24;
    Recorder scroll_sink;
    Mapper scroll_mapper(scroll_config, scroll_sink);
    Decoder d2 = decoder();
    for (const hidpp::Frame &frame : std::vector<hidpp::Frame>{
             {0x11, 0x01, 0x07, 0x00, 0x00, 0xDA},
             {0x11, 0x01, 0x07, 0x10, 0x00, 0x05, 0xFF, 0xD0, 0x00},   // dy = -48
             {0x11, 0x01, 0x07, 0x00, 0x00, 0x00}})
        for (const auto &e : d2.decode(frame))
            scroll_mapper.handle(e);
    CHECK(scroll_sink.wheel_clicks == 2);
    CHECK(scroll_sink.x == 0 && scroll_sink.y == 0);

    // Real capture of hold-Next then hold-Back (diverted, raw X/Y), default
    // config: Next scrolls, Back changes volume, the cursor never moves.
    {
        Decoder d3 = decoder();
        Recorder holds;
        Mapper hold_mapper(config, holds);
        std::string order;
        long next_dy = 0, back_dy = 0;
        for (const auto &frame : hidpp_frames(HOLD_LOG, "vendor"))
            for (const auto &e : d3.decode(frame)) {
                hold_mapper.handle(e);
                if (e.kind == EventKind::HoldStart)
                    order += e.cid == cid::kNext ? 'N' : e.cid == cid::kBack ? 'B' : '?';
                if (e.kind == EventKind::HoldEnd)
                    order += '.';
                if (e.kind == EventKind::HoldMove)
                    (e.cid == cid::kNext ? next_dy : back_dy) += e.dy;
            }
        CHECK(order == "N.B.");
        CHECK(holds.x == 0 && holds.y == 0);
        // steps are emitted as motion accumulates; only a sub-step remainder is left
        CHECK(holds.wheel_clicks != 0);
        CHECK(std::labs(next_dy + holds.wheel_clicks * config.scroll_divisor) < config.scroll_divisor);
        long volume = 0;
        for (const auto &tap : holds.taps)
            volume += tap == std::vector<int>{KEY_VOLUMEUP} ? 1
                    : tap == std::vector<int>{KEY_VOLUMEDOWN} ? -1 : 1000;
        CHECK(volume != 0);
        CHECK(std::labs(back_dy + volume * config.volume_divisor) < config.volume_divisor);
    }

    // Config parsing.
    const char *path = "replay_test.conf";
    { std::ofstream(path) << "# comment\ndouble_click = KEY_LEFTCTRL+KEY_L\nhold_back = volume\n"
                             "hold_next = key:KEY_B\npointer_scale = 1.5\nbogus = 1\n"; }
    Config parsed;
    auto problems = parsed.load(path);
    std::remove(path);
    CHECK(problems.size() == 1);
    CHECK((parsed.double_click == std::vector<int>{KEY_LEFTCTRL, KEY_L}));
    CHECK(parsed.hold_back == HoldAction::Volume && parsed.pointer_scale == 1.5);
    CHECK(parsed.hold_next == HoldAction::Key && parsed.hold_next_keys == std::vector<int>{KEY_B});

    // hold_next = key:KEY_B taps once at hold start and ignores the motion.
    {
        Recorder blank;
        Mapper key_mapper(parsed, blank);
        Decoder d4 = decoder();
        for (const hidpp::Frame &frame : std::vector<hidpp::Frame>{
                 {0x11, 0x01, 0x07, 0x00, 0x00, 0xDA},
                 {0x11, 0x01, 0x07, 0x10, 0x00, 0x05, 0xFF, 0x00, 0x00},
                 {0x11, 0x01, 0x07, 0x00, 0x00, 0x00}})
            for (const auto &e : d4.decode(frame))
                key_mapper.handle(e);
        CHECK(blank.taps.size() == 1 && blank.wheel_clicks == 0 && blank.x == 0);
    }

    // save() writes what load() reads back, for every kind of value.
    {
        const char *saved = "replay_test_saved.conf";
        Config out;
        out.double_click = {KEY_LEFTCTRL, KEY_L};
        out.hold_next = HoldAction::Key;
        out.hold_next_keys = {KEY_B};
        out.hold_back = HoldAction::None;
        out.pointer_scale = 1.25;
        out.scroll_divisor = 45;
        out.volume_divisor = 200;
        CHECK(out.save(saved).empty());
        Config in;
        CHECK(in.load(saved).empty());
        std::remove(saved);
        CHECK(in.double_click == out.double_click && in.hold_next == HoldAction::Key &&
              in.hold_next_keys == out.hold_next_keys && in.hold_back == HoldAction::None &&
              in.pointer_scale == 1.25 && in.scroll_divisor == 45 && in.volume_divisor == 200);
        Config defaults, defaults_back;
        CHECK(defaults.save(saved).empty() && defaults_back.load(saved).empty());
        std::remove(saved);
        CHECK(defaults_back.double_click.empty() && defaults_back.hold_next == HoldAction::Scroll &&
              defaults_back.hold_back == HoldAction::Volume);
        CHECK(chord_text(parse_chord("KEY_LEFTSHIFT+KEY_F5")) == "KEY_LEFTSHIFT+KEY_F5");
    }

    std::printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
    return failures ? 1 : 0;
}
