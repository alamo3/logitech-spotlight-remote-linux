#include "mapper.hpp"

#include <algorithm>
#include <linux/input-event-codes.h>

namespace spotlight {

int Mapper::steps(int delta, int divisor) {
    acc_step_ += delta;
    int n = acc_step_ / std::max(divisor, 1);
    acc_step_ -= n * std::max(divisor, 1);
    return n;
}

void Mapper::handle(const Event &event) {
    switch (event.kind) {
    case EventKind::DoubleClick:
        if (!config_.double_click.empty())
            sink_.tap(config_.double_click);
        break;
    case EventKind::HoldStart:
        reset();
        if (event.cid == cid::kNext && config_.hold_next == HoldAction::Key)
            sink_.tap(config_.hold_next_keys);
        else if (event.cid == cid::kBack && config_.hold_back == HoldAction::Key)
            sink_.tap(config_.hold_back_keys);
        break;
    case EventKind::HoldEnd:
        reset();
        break;
    case EventKind::HoldMove: {
        if (event.cid == cid::kNext || event.cid == cid::kBack) {
            HoldAction action = event.cid == cid::kNext ? config_.hold_next : config_.hold_back;
            if (action == HoldAction::Scroll) {
                // moving the remote up (negative dy) scrolls up
                sink_.wheel(-steps(event.dy, config_.scroll_divisor));
            } else if (action == HoldAction::Volume) {
                int n = -steps(event.dy, config_.volume_divisor);
                for (int i = 0; i < std::abs(n); ++i)
                    sink_.tap({n > 0 ? KEY_VOLUMEUP : KEY_VOLUMEDOWN});
            }
            break;
        }
        // Main button (or unattributed): a diverted hold no longer moves the
        // cursor natively, so put the motion back.
        acc_x_ += event.dx * config_.pointer_scale;
        acc_y_ += event.dy * config_.pointer_scale;
        int dx = static_cast<int>(acc_x_), dy = static_cast<int>(acc_y_);
        acc_x_ -= dx;
        acc_y_ -= dy;
        sink_.move(dx, dy);
        break;
    }
    case EventKind::Battery:
    case EventKind::Reconnect:
        break;
    }
}

}  // namespace spotlight
