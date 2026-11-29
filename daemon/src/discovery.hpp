#pragma once

#include <optional>
#include <string>

namespace spotlight {

// /dev/hidrawN of the HID++ (vendor usage page) interface of a Spotlight USB
// receiver, if one is plugged in.
std::optional<std::string> find_hidpp_node();

}  // namespace spotlight
