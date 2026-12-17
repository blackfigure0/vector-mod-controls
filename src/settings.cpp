#include "settings.hpp"

#include <algorithm>

namespace controls {
namespace {

constexpr std::array arrows{key(38), key(37), key(40), key(39)};
using BindingMap = std::array<ActionBinding, action_count>;

bool can_share(size_t earlier, size_t later) noexcept {
    if (earlier >= gameplay_count) return false;
    const auto later_group = action_definitions[later].group;
    return later_group == ActionGroup::spectator
        || (later_group == ActionGroup::runner && action_definitions[earlier].group == ActionGroup::hunter);
}

bool uses(const ActionBinding& pair, Binding binding) noexcept {
    return std::ranges::any_of(pair, [&](auto candidate) { return bindings_overlap(candidate, binding); });
}

BindingMap requested_bindings(const Preferences& preferences, bool custom) noexcept {
    BindingMap result{};
    const auto& gameplay = custom ? preferences.bindings : defaults;
    for (size_t index = 0; index < gameplay_count; ++index) {
        result[index] = {gameplay[index], index < arrows.size() ? arrows[index] : unbound};
    }
    for (size_t index = gameplay_count; index < first_spectator_action; ++index) {
        const auto display_index = index - gameplay_count;
        result[index] = {preferences.display_overrides[display_index].value_or(action_definitions[index].primary), unbound};
    }
    for (size_t index = first_spectator_action; index < result.size(); ++index) {
        result[index] = spectator_bindings(preferences, static_cast<Action>(index));
    }

    constexpr auto names = static_cast<size_t>(Action::player_names);
    constexpr auto right_shift = key(161);
    if (!preferences.display_overrides[names - gameplay_count]
        && std::any_of(result.begin(), result.begin() + gameplay_count, [&](const auto& pair) {
            return uses(pair, result[names][0]);
        })) {
        if (!std::any_of(result.begin(), result.begin() + names, [&](const auto& pair) {
            return uses(pair, right_shift);
        })) {
            result[names][0] = right_shift;
        }
    }
    return result;
}

std::optional<BindingConflict> added_conflict(const BindingMap& before, const BindingMap& after) noexcept {
    for (size_t first = 0; first < after.size(); ++first) {
        for (size_t second = first; second < after.size(); ++second) {
            if (can_share(first, second) || (first == second && first < first_spectator_action)) continue;
            const size_t slots = second < gameplay_count ? 1 : 2;
            for (size_t a = 0; a < slots; ++a) {
                for (size_t b = first == second ? a + 1 : 0; b < slots; ++b) {
                    if (bindings_overlap(after[first][a], after[second][b])
                        && (after[first][a] != before[first][a] || after[second][b] != before[second][b])) {
                        return BindingConflict{static_cast<Action>(first), static_cast<Action>(second)};
                    }
                }
            }
        }
    }
    return std::nullopt;
}

std::optional<Binding> read_override(const vmod_api& api, std::string_view name) noexcept {
    char value[32]{};
    uint32_t size = 0;
    if (api.get_setting(api.context, vmod::view(name), value, sizeof(value), &size) != VMOD_OK
        || !size || size > sizeof(value)) return std::nullopt;
    const std::string_view stored(value, size - 1);
    return stored == "0" ? std::optional(unbound) : parse_binding(stored);
}

}

ActionBinding spectator_bindings(const Preferences& preferences, Action action) noexcept {
    const auto index = static_cast<size_t>(action);
    const auto display_index = index - gameplay_count;
    const auto& primary = preferences.display_overrides[display_index];
    const auto& alternate = preferences.spectator_alternates[index - first_spectator_action];
    const auto& built_in = action_definitions[index];
    return {primary.value_or(built_in.primary), alternate.value_or(primary ? unbound : built_in.alternate)};
}

void assign_binding(Preferences& preferences, BindingTarget target, Binding value) noexcept {
    const auto index = static_cast<size_t>(target.action);
    if (index < gameplay_count) {
        preferences.bindings[index] = value;
        return;
    }
    auto& primary = preferences.display_overrides[index - gameplay_count];
    if (index >= first_spectator_action) {
        auto& alternate = preferences.spectator_alternates[index - first_spectator_action];
        const auto current = spectator_bindings(preferences, target.action);
        if (current[static_cast<size_t>(target.slot)] == value) return;
        if (target.slot == BindingSlot::alternate) {
            alternate = value;
            return;
        }
        if (!alternate && current[1].code) alternate = current[1];
    }
    primary = value;
}

void restore_display_defaults(Preferences& preferences, Action action) noexcept {
    const auto index = static_cast<size_t>(action);
    preferences.display_overrides[index - gameplay_count].reset();
    if (index >= first_spectator_action) preferences.spectator_alternates[index - first_spectator_action].reset();
}

Bindings gameplay_bindings(const Preferences& preferences) noexcept {
    auto result = preferences.bindings;
    for (size_t later = 1; later < result.size(); ++later) {
        for (size_t earlier = 0; earlier < later; ++earlier) {
            if (!can_share(earlier, later) && bindings_overlap(result[earlier], result[later])) {
                result[later] = unbound;
                break;
            }
        }
    }
    return result;
}

DisplayBindings display_bindings(const Preferences& preferences) noexcept {
    auto bindings = requested_bindings(preferences, preferences.enabled);
    for (size_t index = gameplay_count; index < bindings.size(); ++index) {
        for (auto& binding : bindings[index]) {
            for (size_t earlier = 0; earlier < index && binding.code; ++earlier) {
                if (!can_share(earlier, index) && uses(bindings[earlier], binding)) binding = unbound;
            }
        }
        if (bindings_overlap(bindings[index][0], bindings[index][1])) bindings[index][1] = unbound;
    }
    DisplayBindings result;
    std::copy(bindings.begin() + gameplay_count, bindings.end(), result.begin());
    return result;
}

std::optional<BindingConflict> existing_conflict(const Preferences& preferences) noexcept {
    if (const auto conflict = added_conflict({}, requested_bindings(preferences, preferences.enabled))) return conflict;
    return preferences.enabled ? std::nullopt : added_conflict({}, requested_bindings(preferences, true));
}

std::optional<BindingConflict> new_conflict(const Preferences& before, const Preferences& after) noexcept {
    if (const auto conflict = added_conflict(requested_bindings(before, true), requested_bindings(after, true))) {
        return conflict;
    }
    if (before.enabled && after.enabled) return std::nullopt;
    return added_conflict(requested_bindings(before, before.enabled), requested_bindings(after, after.enabled));
}

Preferences load_preferences(const vmod_api& api) noexcept {
    Preferences preferences;
    preferences.enabled = vmod::bool_setting(api, "enabled").value_or(preferences.enabled);
    preferences.background = vmod::bool_setting(api, "background").value_or(false);
    for (size_t index = 0; index < gameplay_count; ++index) {
        if (const auto binding = read_override(api, action_definitions[index].setting); binding && binding->code) {
            preferences.bindings[index] = *binding;
        }
    }
    for (size_t index = gameplay_count; index < action_count; ++index) {
        const auto& action = action_definitions[index];
        preferences.display_overrides[index - gameplay_count] = read_override(api, action.setting);
        if (!action.alternate_setting.empty()) {
            preferences.spectator_alternates[index - first_spectator_action] = read_override(api, action.alternate_setting);
        }
    }
    return preferences;
}

bool save_changes(const vmod_api& api, const Preferences& before, const Preferences& after) {
    std::string update{"{"};
    const auto field = [&](std::string_view name, std::string_view value) {
        if (update.size() > 1) {
            update += ',';
        }
        update += '"';
        update += name;
        update += "\":";
        update += value;
    };
    if (before.enabled != after.enabled) {
        field("enabled", after.enabled ? "true" : "false");
    }
    if (before.background != after.background) {
        field("background", after.background ? "true" : "false");
    }
    for (size_t index = 0; index < gameplay_count; ++index) {
        if (before.bindings[index] != after.bindings[index]) {
            field(action_definitions[index].setting, '"' + format_binding(after.bindings[index]) + '"');
        }
    }
    for (size_t index = 0; index < display_count; ++index) {
        if (before.display_overrides[index] == after.display_overrides[index]) continue;
        const auto& override = after.display_overrides[index];
        field(action_definitions[gameplay_count + index].setting, '"' + (override ? format_binding(*override) : "default") + '"');
    }
    for (size_t index = 0; index < spectator_count; ++index) {
        if (before.spectator_alternates[index] == after.spectator_alternates[index]) continue;
        const auto& alternate = after.spectator_alternates[index];
        field(action_definitions[first_spectator_action + index].alternate_setting, '"' + (alternate ? format_binding(*alternate) : "default") + '"');
    }
    if (update.size() == 1) {
        return true;
    }
    update += '}';
    return api.save_settings(api.context, vmod::view(update)) == VMOD_OK;
}

}