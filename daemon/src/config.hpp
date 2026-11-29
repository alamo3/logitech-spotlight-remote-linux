#pragma once

#include <string>
#include <vector>

namespace spotlight {

// What holding Next or Back does. Scroll and Volume follow the remote's
// up/down motion during the hold; Key taps a chord once when the hold starts.
enum class HoldAction { None, Scroll, Volume, Key };

struct Config {
    // Keys tapped on a double-click of the main button. Empty by default:
    // like the vendor app, double-click switches the overlay's pointer mode,
    // which the overlay does itself from the double_click event.
    std::vector<int> double_click;
    // Hold Next / Back and move the remote up or down. Undiverted, a hold does
    // nothing useful, and a short press stays a native arrow key either way
    // (docs/captures/hold-next-back.log), so these are on by default.
    HoldAction hold_next = HoldAction::Scroll;
    HoldAction hold_back = HoldAction::Volume;
    std::vector<int> hold_next_keys, hold_back_keys;   // for HoldAction::Key
    double pointer_scale = 1.0;         // raw hold-move units -> cursor units
    // A full up-down sweep of the wrist is roughly 2000 raw units.
    int scroll_divisor = 60;            // raw units per wheel click
    int volume_divisor = 150;           // raw units per volume step

    // ~/.config/spotlightd/config ($XDG_CONFIG_HOME honoured)
    static std::string default_path();
    // "key = value" lines, '#' comments. Returns one message per problem; a
    // missing file is not a problem.
    std::vector<std::string> load(const std::string &path);
    // Writes every key (comments in an existing file are not kept). Creates
    // the directory. Returns an error message, empty on success.
    std::string save(const std::string &path) const;
};

}  // namespace spotlight
