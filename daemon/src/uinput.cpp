#include "uinput.hpp"

#include <cerrno>
#include <cstring>
#include <sstream>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace spotlight {

namespace {
#define K(name) {#name, name}
const std::pair<const char *, int> kKeys[] = {
    K(KEY_ESC), K(KEY_ENTER), K(KEY_SPACE), K(KEY_TAB), K(KEY_BACKSPACE), K(KEY_DELETE),
    K(KEY_LEFT), K(KEY_RIGHT), K(KEY_UP), K(KEY_DOWN),
    K(KEY_PAGEUP), K(KEY_PAGEDOWN), K(KEY_HOME), K(KEY_END),
    K(KEY_LEFTCTRL), K(KEY_LEFTSHIFT), K(KEY_LEFTALT), K(KEY_LEFTMETA),
    K(KEY_A), K(KEY_B), K(KEY_C), K(KEY_D), K(KEY_E), K(KEY_F), K(KEY_G), K(KEY_H), K(KEY_I),
    K(KEY_J), K(KEY_K), K(KEY_L), K(KEY_M), K(KEY_N), K(KEY_O), K(KEY_P), K(KEY_Q), K(KEY_R),
    K(KEY_S), K(KEY_T), K(KEY_U), K(KEY_V), K(KEY_W), K(KEY_X), K(KEY_Y), K(KEY_Z),
    K(KEY_0), K(KEY_1), K(KEY_2), K(KEY_3), K(KEY_4), K(KEY_5), K(KEY_6), K(KEY_7), K(KEY_8),
    K(KEY_9), K(KEY_DOT), K(KEY_COMMA), K(KEY_MINUS), K(KEY_EQUAL),
    K(KEY_F1), K(KEY_F2), K(KEY_F3), K(KEY_F4), K(KEY_F5), K(KEY_F6), K(KEY_F7), K(KEY_F8),
    K(KEY_F9), K(KEY_F10), K(KEY_F11), K(KEY_F12),
    K(KEY_VOLUMEUP), K(KEY_VOLUMEDOWN), K(KEY_MUTE),
    K(KEY_PLAYPAUSE), K(KEY_NEXTSONG), K(KEY_PREVIOUSSONG),
    K(KEY_BRIGHTNESSUP), K(KEY_BRIGHTNESSDOWN),
};
#undef K

[[noreturn]] void fail(const char *what) {
    throw std::system_error(errno, std::generic_category(), what);
}
}  // namespace

std::optional<int> key_code(const std::string &name) {
    for (const auto &[key, code] : kKeys)
        if (name == key)
            return code;
    return std::nullopt;
}

std::vector<int> parse_chord(const std::string &text) {
    std::vector<int> out;
    std::istringstream in(text);
    for (std::string part; std::getline(in, part, '+');) {
        auto code = key_code(part);
        if (!code)
            return {};
        out.push_back(*code);
    }
    return out;
}

std::string chord_text(const std::vector<int> &keys) {
    std::string out;
    for (int wanted : keys)
        for (const auto &[name, code] : kKeys)
            if (code == wanted) {
                out += (out.empty() ? "" : "+") + std::string(name);
                break;
            }
    return out;
}

std::vector<std::string> key_names() {
    std::vector<std::string> out;
    for (const auto &[name, code] : kKeys)
        out.emplace_back(name);
    return out;
}

UInput::UInput() {
    fd_ = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0)
        fail("open /dev/uinput");
    bool ok = ::ioctl(fd_, UI_SET_EVBIT, EV_KEY) == 0 && ::ioctl(fd_, UI_SET_EVBIT, EV_REL) == 0;
    for (const auto &[name, code] : kKeys)
        ok = ok && ::ioctl(fd_, UI_SET_KEYBIT, code) == 0;
    // BTN_LEFT is never pressed; libinput needs it to classify this as a pointer.
    ok = ok && ::ioctl(fd_, UI_SET_KEYBIT, BTN_LEFT) == 0;
    for (int rel : {REL_X, REL_Y, REL_WHEEL})
        ok = ok && ::ioctl(fd_, UI_SET_RELBIT, rel) == 0;

    uinput_setup setup{};
    setup.id.bustype = BUS_VIRTUAL;
    setup.id.vendor = 0x046D;
    setup.id.product = 0xC53E;
    setup.id.version = 1;
    std::strncpy(setup.name, "Logitech Spotlight (spotlightd)", sizeof setup.name - 1);
    ok = ok && ::ioctl(fd_, UI_DEV_SETUP, &setup) == 0 && ::ioctl(fd_, UI_DEV_CREATE) == 0;
    if (!ok) {
        int err = errno;
        ::close(fd_);
        errno = err;
        fail("configure uinput device");
    }
}

UInput::~UInput() {
    if (fd_ >= 0) {
        ::ioctl(fd_, UI_DEV_DESTROY);
        ::close(fd_);
    }
}

void UInput::write_event(int type, int code, int value) {
    input_event ev{};
    ev.type = static_cast<unsigned short>(type);
    ev.code = static_cast<unsigned short>(code);
    ev.value = value;
    // Injection is best effort; a full queue only drops this one event.
    (void)!::write(fd_, &ev, sizeof ev);
}

void UInput::move(int dx, int dy) {
    if (!dx && !dy)
        return;
    if (dx)
        write_event(EV_REL, REL_X, dx);
    if (dy)
        write_event(EV_REL, REL_Y, dy);
    write_event(EV_SYN, SYN_REPORT, 0);
}

void UInput::wheel(int clicks) {
    if (!clicks)
        return;
    write_event(EV_REL, REL_WHEEL, clicks);
    write_event(EV_SYN, SYN_REPORT, 0);
}

void UInput::tap(const std::vector<int> &keys) {
    if (keys.empty())
        return;
    for (int key : keys)
        write_event(EV_KEY, key, 1);
    write_event(EV_SYN, SYN_REPORT, 0);
    for (auto it = keys.rbegin(); it != keys.rend(); ++it)
        write_event(EV_KEY, *it, 0);
    write_event(EV_SYN, SYN_REPORT, 0);
}

}  // namespace spotlight
