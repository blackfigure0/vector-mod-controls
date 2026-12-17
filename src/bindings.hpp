#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace controls {

enum class Action : uint8_t {
    up, left, down, right, shoot, crouch,
    match_ui, player_names, spectator_camera, spectator_left, spectator_right, spectator_up, spectator_down
};

enum class BindingSlot : uint8_t { primary, alternate };

struct BindingTarget {
    Action action;
    BindingSlot slot = BindingSlot::primary;
    bool operator==(const BindingTarget&) const = default;
};

struct Binding {
    uint32_t code;
    uint8_t controller;
    bool operator==(const Binding&) const = default;
};

inline constexpr uint8_t controller_count = 4;
constexpr Binding key(uint8_t code) noexcept { return {code, controller_count}; }
constexpr Binding xbox(uint8_t controller, uint32_t button) noexcept { return {button, controller}; }
constexpr Binding unbound = key(0);
using ActionBinding = std::array<Binding, 2>;

enum class ActionGroup { movement, hunter, runner, hud, spectator };
enum class Routing { held, pulse, display };

struct ActionDefinition {
    Action id;
    std::string_view setting;
    std::string_view caption;
    ActionGroup group;
    Routing routing;
    Binding primary;
    Binding alternate = unbound;
    std::string_view alternate_setting{};
};

inline constexpr uint8_t left_shift_key = 0xa0;
inline constexpr std::array action_definitions{
    ActionDefinition{Action::up, "up", "Up", ActionGroup::movement, Routing::held, key('W')},
    ActionDefinition{Action::left, "left", "Left", ActionGroup::movement, Routing::held, key('A')},
    ActionDefinition{Action::down, "down", "Down", ActionGroup::movement, Routing::held, key('S')},
    ActionDefinition{Action::right, "right", "Right", ActionGroup::movement, Routing::held, key('D')},
    ActionDefinition{Action::shoot, "shoot", "Hunter shoot", ActionGroup::hunter, Routing::pulse, key('Q')},
    ActionDefinition{Action::crouch, "crouch", "Runner crouch", ActionGroup::runner, Routing::held, key('E')},
    ActionDefinition{Action::match_ui, "match-ui", "Show match UI", ActionGroup::hud, Routing::display, key(9)},
    ActionDefinition{Action::player_names, "player-names", "Show player names", ActionGroup::hud, Routing::display, key(left_shift_key)},
    ActionDefinition{Action::spectator_camera, "spectator-camera", "Toggle camera", ActionGroup::spectator, Routing::display, key('V'), unbound, "spectator-camera-alternate"},
    ActionDefinition{Action::spectator_left, "spectator-left", "Left / previous", ActionGroup::spectator, Routing::display, key(37), key('A'), "spectator-left-alternate"},
    ActionDefinition{Action::spectator_right, "spectator-right", "Right / next", ActionGroup::spectator, Routing::display, key(39), key('D'), "spectator-right-alternate"},
    ActionDefinition{Action::spectator_up, "spectator-up", "Move up", ActionGroup::spectator, Routing::display, key(38), key('W'), "spectator-up-alternate"},
    ActionDefinition{Action::spectator_down, "spectator-down", "Move down", ActionGroup::spectator, Routing::display, key(40), key('S'), "spectator-down-alternate"}
};

inline constexpr std::size_t gameplay_count = static_cast<std::size_t>(Action::match_ui);
inline constexpr auto action_count = action_definitions.size();
inline constexpr auto display_count = action_count - gameplay_count;
inline constexpr auto first_spectator_action = static_cast<std::size_t>(Action::spectator_camera);
inline constexpr auto spectator_count = action_count - first_spectator_action;
static_assert(gameplay_count <= 8);
static_assert([] {
    for (std::size_t index = 0; index < action_definitions.size(); ++index) {
        const auto& action = action_definitions[index];
        if (static_cast<std::size_t>(action.id) != index
            || (action.routing == Routing::display) != (index >= gameplay_count)
            || (action.group == ActionGroup::spectator) != (index >= first_spectator_action)
            || !action.alternate_setting.empty() != (action.group == ActionGroup::spectator)) return false;
    }
    return true;
}());

constexpr uint8_t bit(Action action) noexcept {
    if (action == Action::shoot) return 1u << 5;
    if (action == Action::crouch) return 1u << 6;
    return static_cast<uint8_t>(1u << static_cast<unsigned>(action));
}

constexpr uint8_t routing_mask(Routing routing) noexcept {
    uint8_t mask = 0;
    for (std::size_t index = 0; index < gameplay_count; ++index) {
        const auto& action = action_definitions[index];
        if (action.routing == routing) mask |= bit(action.id);
    }
    return mask;
}

using Bindings = std::array<Binding, gameplay_count>;
using DisplayBindings = std::array<ActionBinding, display_count>;
using DisplayOverrides = std::array<std::optional<Binding>, display_count>;

inline constexpr auto defaults = [] {
    Bindings bindings{};
    for (std::size_t index = 0; index < bindings.size(); ++index) {
        bindings[index] = action_definitions[index].primary;
    }
    return bindings;
}();

struct Button {
    std::string_view name;
    uint32_t mask;
};

inline constexpr std::array xbox_buttons{
    Button{"A", 0x1000}, Button{"B", 0x2000}, Button{"Back", 0x0020},
    Button{"DPadDown", 0x0002}, Button{"DPadLeft", 0x0004}, Button{"DPadRight", 0x0008},
    Button{"DPadUp", 0x0001}, Button{"LB", 0x0100}, Button{"LS", 0x0040},
    Button{"LT", 0x10000}, Button{"RB", 0x0200}, Button{"RS", 0x0080},
    Button{"RT", 0x20000}, Button{"Start", 0x0010}, Button{"X", 0x4000}, Button{"Y", 0x8000}
};

static_assert(std::ranges::is_sorted(xbox_buttons, {}, &Button::name));

struct Snapshot {
    std::bitset<256> keys;
    std::array<uint32_t, controller_count> controllers{};
};

std::optional<Binding> parse_binding(std::string_view text) noexcept;
std::string format_binding(Binding binding);
std::string_view controller_button_name(Binding binding) noexcept;
bool is_down(const Snapshot& input, Binding binding) noexcept;
bool bindings_overlap(Binding first, Binding second) noexcept;

class Capture final {
public:
    void begin(BindingTarget target) noexcept;
    void cancel() noexcept { action_.reset(); }
    void reset_baseline() noexcept { previous_.reset(); }
    [[nodiscard]] bool active() const noexcept { return action_.has_value(); }
    [[nodiscard]] std::optional<BindingTarget> action() const noexcept { return action_; }
    std::optional<std::pair<BindingTarget, Binding>> update(const Snapshot& input, bool focused) noexcept;

private:
    std::optional<BindingTarget> action_;
    std::optional<Snapshot> previous_;
};

}