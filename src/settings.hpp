#pragma once

#include "bindings.hpp"

#include <vmod/sdk.hpp>

namespace controls {

struct Preferences {
    Bindings bindings = defaults;
    DisplayOverrides display_overrides{};
    std::array<std::optional<Binding>, spectator_count> spectator_alternates{};
    bool enabled = true;
    bool background = false;
    bool operator==(const Preferences&) const = default;
};

struct BindingConflict {
    Action action;
    Action other;
};

Bindings gameplay_bindings(const Preferences&) noexcept;
DisplayBindings display_bindings(const Preferences&) noexcept;
ActionBinding spectator_bindings(const Preferences&, Action action) noexcept;
void assign_binding(Preferences&, BindingTarget target, Binding value) noexcept;
void restore_display_defaults(Preferences&, Action action) noexcept;
std::optional<BindingConflict> existing_conflict(const Preferences&) noexcept;
std::optional<BindingConflict> new_conflict(const Preferences& before, const Preferences& after) noexcept;
Preferences load_preferences(const vmod_api& api) noexcept;
bool save_changes(const vmod_api& api, const Preferences& before, const Preferences& after);

}