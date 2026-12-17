#include "router.hpp"

namespace controls {
namespace {

constexpr auto pulse = std::chrono::milliseconds{80};
constexpr auto held_actions = routing_mask(Routing::held);
constexpr auto pulse_actions = routing_mask(Routing::pulse);

uint8_t pressed_actions(const Bindings& bindings, const Snapshot& input) noexcept {
    uint8_t pressed = 0;
    for (size_t index = 0; index < bindings.size(); ++index) {
        if (is_down(input, bindings[index])) {
            pressed |= bit(action_definitions[index].id);
        }
    }
    return pressed;
}

}

void Router::rearm() noexcept {
    held_ = abilities_ = 0;
    blocked_ = held_actions | pulse_actions;
}

uint8_t Router::update(const Bindings& bindings, const Snapshot& input, bool usable,
                       std::chrono::milliseconds now) noexcept {
    const auto pressed = pressed_actions(bindings, input);
    if (!usable) {
        rearm();
        blocked_ = pressed;
        return 0;
    }
    blocked_ &= pressed;
    const auto active = static_cast<uint8_t>(pressed & ~blocked_);
    for (size_t index = 0; index < bindings.size(); ++index) {
        const auto mask = bit(action_definitions[index].id);
        if (!(pulse_actions & mask)) continue;
        if (!(abilities_ & mask) && (active & mask) && !(held_ & mask)) {
            abilities_ |= mask;
            until_[index] = now + pulse;
        } else if (!(active & mask) && now >= until_[index]) {
            abilities_ &= static_cast<uint8_t>(~mask);
        }
    }
    held_ = active;
    return (held_ & held_actions) | abilities_;
}

}