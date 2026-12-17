#include "bindings.hpp"

#include <algorithm>
#include <charconv>

namespace controls {
namespace {

constexpr std::string_view xbox_prefix = "xbox:";

struct ModifierKeys {
    uint32_t combined;
    uint32_t left;
    uint32_t right;
};

constexpr ModifierKeys shift_keys{0x10, 0xa0, 0xa1};
constexpr ModifierKeys control_keys{0x11, 0xa2, 0xa3};
constexpr ModifierKeys alt_keys{0x12, 0xa4, 0xa5};
constexpr std::array modifier_keys{shift_keys, control_keys, alt_keys};

std::optional<Binding> first_pressed(const Snapshot& current, const Snapshot& previous) noexcept {
    for (uint8_t slot = 0; slot < controller_count; ++slot) {
        const auto fresh = current.controllers[slot] & ~previous.controllers[slot];
        for (const auto& button : xbox_buttons) {
            if (fresh & button.mask) {
                return xbox(slot, button.mask);
            }
        }
    }
    const auto fresh = current.keys & ~previous.keys;
    constexpr size_t escape_key = 27;
    for (size_t code = 8; code < fresh.size(); ++code) {
        if (code == escape_key) continue;
        const auto modifier = std::ranges::find(modifier_keys, code, &ModifierKeys::combined);
        if (modifier != modifier_keys.end()
            && (current.keys[modifier->left] || current.keys[modifier->right])) continue;
        if (fresh[code]) {
            return key(static_cast<uint8_t>(code));
        }
    }
    return std::nullopt;
}

}

std::optional<Binding> parse_binding(std::string_view text) noexcept {
    if (text.starts_with(xbox_prefix)) {
        text.remove_prefix(xbox_prefix.size());
        if (text.size() < 3 || text[0] < '0' || text[0] > '3' || text[1] != ':') {
            return std::nullopt;
        }
        const auto button = std::ranges::find(xbox_buttons, text.substr(2), &Button::name);
        if (button == xbox_buttons.end()) {
            return std::nullopt;
        }
        return xbox(static_cast<uint8_t>(text[0] - '0'), button->mask);
    }
    if (text.empty()) {
        return std::nullopt;
    }
    unsigned code = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, code);
    if (result.ec != std::errc{} || result.ptr != end || code == 0 || code > 255) {
        return std::nullopt;
    }
    return key(static_cast<uint8_t>(code));
}

std::string format_binding(Binding binding) {
    if (binding.controller == controller_count) {
        return std::to_string(binding.code);
    }
    const auto name = controller_button_name(binding);
    if (name.empty()) {
        return {};
    }
    return std::string(xbox_prefix) + static_cast<char>('0' + binding.controller) + ":" + std::string(name);
}

std::string_view controller_button_name(Binding binding) noexcept {
    if (binding.controller >= controller_count) return {};
    const auto button = std::ranges::find(xbox_buttons, binding.code, &Button::mask);
    return button == xbox_buttons.end() ? std::string_view{} : button->name;
}

bool is_down(const Snapshot& input, Binding binding) noexcept {
    if (binding.controller < controller_count) {
        return (input.controllers[binding.controller] & binding.code) != 0;
    }
    return binding.controller == controller_count && binding.code < input.keys.size() && input.keys[binding.code];
}

bool bindings_overlap(Binding first, Binding second) noexcept {
    if (!first.code || !second.code || first.controller != second.controller) return false;
    if (first == second) return true;
    if (first.controller != controller_count) return false;
    const auto matches_side = [](uint32_t modifier, uint32_t side) {
        const auto keys = std::ranges::find(modifier_keys, modifier, &ModifierKeys::combined);
        return keys != modifier_keys.end() && (side == keys->left || side == keys->right);
    };
    return matches_side(first.code, second.code) || matches_side(second.code, first.code);
}

void Capture::begin(BindingTarget target) noexcept {
    action_ = target;
    reset_baseline();
}

std::optional<std::pair<BindingTarget, Binding>> Capture::update(const Snapshot& input, bool focused) noexcept {
    if (!action_) {
        return std::nullopt;
    }
    const auto binding = focused && previous_ ? first_pressed(input, *previous_) : std::nullopt;
    previous_ = input;
    if (!binding) {
        return std::nullopt;
    }
    const auto target = *action_;
    cancel();
    return std::pair{target, *binding};
}

}