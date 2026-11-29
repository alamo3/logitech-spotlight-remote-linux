#pragma once

#include "config.hpp"
#include "spotlight.hpp"
#include "uinput.hpp"

namespace spotlight {

// Turns device events into injected input according to the config.
class Mapper {
public:
    Mapper(const Config &config, Sink &sink) : config_(config), sink_(sink) {}
    void handle(const Event &event);
    void reset() { acc_x_ = acc_y_ = acc_step_ = 0; }

private:
    int steps(int delta, int divisor);

    const Config &config_;
    Sink &sink_;
    double acc_x_ = 0, acc_y_ = 0;
    int acc_step_ = 0;
};

}  // namespace spotlight
