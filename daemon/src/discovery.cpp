#include "discovery.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace spotlight {

namespace {
// HID_ID=<bus>:<vendor>:<product>; bus 0003 = USB. 046D:C53E is the receiver.
const char *const kReceiverIds[] = {"0003:0000046D:0000C53E"};

bool contains(const std::string &hay, std::initializer_list<unsigned char> needle) {
    return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                       [](char a, unsigned char b) {
                           return static_cast<unsigned char>(a) == b;
                       }) != hay.end();
}
}  // namespace

std::optional<std::string> find_hidpp_node() {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<fs::path> nodes;
    for (const auto &entry : fs::directory_iterator("/sys/class/hidraw", ec))
        nodes.push_back(entry.path());
    std::sort(nodes.begin(), nodes.end());

    for (const auto &node : nodes) {
        std::ifstream uevent(node / "device" / "uevent");
        bool match = false;
        for (std::string line; std::getline(uevent, line);) {
            if (line.rfind("HID_ID=", 0) != 0)
                continue;
            std::transform(line.begin(), line.end(), line.begin(), ::toupper);
            for (const char *id : kReceiverIds)
                match |= line.substr(7) == id;
        }
        if (!match)
            continue;
        std::ifstream desc(node / "device" / "report_descriptor", std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(desc)), {});
        // vendor usage page 0xFF00 carrying report ids 0x10 and 0x11
        if (contains(bytes, {0x06, 0x00, 0xFF}) && contains(bytes, {0x85, 0x10}) &&
            contains(bytes, {0x85, 0x11}))
            return "/dev/" + node.filename().string();
    }
    return std::nullopt;
}

}  // namespace spotlight
