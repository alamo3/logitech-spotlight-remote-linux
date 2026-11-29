#pragma once

#include <optional>
#include <string>
#include <vector>

namespace spotlight {

// Where mapped actions go. An interface so tests can record instead of inject.
struct Sink {
    virtual ~Sink() = default;
    virtual void move(int dx, int dy) = 0;
    virtual void wheel(int clicks) = 0;
    virtual void tap(const std::vector<int> &keys) = 0;  // chord: press all, release all
};

// "KEY_B" -> code; nullopt when the name is not in the table.
std::optional<int> key_code(const std::string &name);
// "KEY_LEFTCTRL+KEY_L" -> codes; empty when any part is unknown.
std::vector<int> parse_chord(const std::string &text);
// The reverse of parse_chord (unknown codes are skipped).
std::string chord_text(const std::vector<int> &keys);
// Every key name the daemon can inject, in table order.
std::vector<std::string> key_names();

// Virtual pointer + keyboard created through /dev/uinput.
class UInput : public Sink {
public:
    UInput();  // throws std::system_error
    ~UInput() override;
    UInput(const UInput &) = delete;
    UInput &operator=(const UInput &) = delete;

    void move(int dx, int dy) override;
    void wheel(int clicks) override;
    void tap(const std::vector<int> &keys) override;

private:
    void write_event(int type, int code, int value);
    int fd_ = -1;
};

}  // namespace spotlight
