#include "config.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "uinput.hpp"

namespace spotlight {

namespace {
std::string trim(const std::string &s) {
    const char *ws = " \t\r\n";
    size_t a = s.find_first_not_of(ws);
    if (a == std::string::npos)
        return "";
    return s.substr(a, s.find_last_not_of(ws) - a + 1);
}
}  // namespace

std::string Config::default_path() {
    if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg)
        return std::string(xdg) + "/spotlightd/config";
    const char *home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.config/spotlightd/config";
}

std::vector<std::string> Config::load(const std::string &path) {
    std::vector<std::string> problems;
    std::ifstream in(path);
    int number = 0;
    for (std::string line; std::getline(in, line);) {
        ++number;
        line = trim(line.substr(0, line.find('#')));
        if (line.empty())
            continue;
        auto bad = [&](const std::string &why) {
            problems.push_back(path + ":" + std::to_string(number) + ": " + why);
        };
        size_t eq = line.find('=');
        if (eq == std::string::npos) {
            bad("expected key = value");
            continue;
        }
        const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));

        auto hold = [&](HoldAction &target, std::vector<int> &keys) {
            if (value == "none") target = HoldAction::None;
            else if (value == "scroll") target = HoldAction::Scroll;
            else if (value == "volume") target = HoldAction::Volume;
            else if (value.rfind("key:", 0) == 0) {
                // e.g. key:KEY_B to blank the screen in most presentation tools
                auto chord = parse_chord(trim(value.substr(4)));
                if (chord.empty()) {
                    bad("unknown key in '" + value + "'");
                } else {
                    target = HoldAction::Key;
                    keys = chord;
                }
            } else bad("expected none, scroll, volume or key:<KEY_NAME[+KEY_NAME]>");
        };
        auto positive = [&](auto &target) {
            char *end = nullptr;
            double v = std::strtod(value.c_str(), &end);
            if (end == value.c_str() || *end || v <= 0) bad("expected a positive number");
            else target = static_cast<std::remove_reference_t<decltype(target)>>(v);
        };

        if (key == "double_click") {
            if (value == "none") {
                double_click.clear();
            } else if (auto chord = parse_chord(value); !chord.empty()) {
                double_click = chord;
            } else {
                bad("unknown key in '" + value + "'");
            }
        } else if (key == "hold_next") hold(hold_next, hold_next_keys);
        else if (key == "hold_back") hold(hold_back, hold_back_keys);
        else if (key == "pointer_scale") positive(pointer_scale);
        else if (key == "scroll_divisor") positive(scroll_divisor);
        else if (key == "volume_divisor") positive(volume_divisor);
        else bad("unknown key '" + key + "'");
    }
    return problems;
}

std::string Config::save(const std::string &path) const {
    auto hold = [](HoldAction action, const std::vector<int> &keys) -> std::string {
        switch (action) {
        case HoldAction::Scroll: return "scroll";
        case HoldAction::Volume: return "volume";
        case HoldAction::Key: return "key:" + chord_text(keys);
        case HoldAction::None: break;
        }
        return "none";
    };
    std::ostringstream text;
    text << "# spotlightd configuration. See examples/config in the source tree for\n"
            "# what each key means. Written by spotlight-settings.\n"
         << "double_click = " << (double_click.empty() ? "none" : chord_text(double_click)) << "\n"
         << "hold_next = " << hold(hold_next, hold_next_keys) << "\n"
         << "hold_back = " << hold(hold_back, hold_back_keys) << "\n"
         << "pointer_scale = " << pointer_scale << "\n"
         << "scroll_divisor = " << scroll_divisor << "\n"
         << "volume_divisor = " << volume_divisor << "\n";

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path target(path);
    if (target.has_parent_path())
        fs::create_directories(target.parent_path(), ec);
    // write beside the target, then rename: readers never see half a file
    const fs::path temp = target.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::trunc);
        out << text.str();
        if (!out.flush())
            return "cannot write " + temp.string();
    }
    fs::rename(temp, target, ec);
    if (ec) {
        fs::remove(temp, ec);
        return "cannot replace " + path;
    }
    return "";
}

}  // namespace spotlight
