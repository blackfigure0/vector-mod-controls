#include "editor.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <vmod/binding_label.hpp>

#include <array>
#include <vector>
#include <algorithm>
#include <utility>

namespace controls {
namespace {

constexpr uint32_t first_binding = 10;
constexpr uint32_t capture_primary = first_binding + static_cast<uint32_t>(action_count);
constexpr uint32_t capture_alternate = capture_primary + 1;
constexpr uint32_t clear_primary = capture_primary + 2;
constexpr uint32_t clear_alternate = capture_primary + 3;
constexpr uint32_t page_flags = VMOD_MENU_LEGACY_FRAME | VMOD_MENU_NO_BACK | VMOD_MENU_CUSTOM_BACK;

std::string action_caption(const vmod::Translator& translator, Action action) {
    return translator.text(action_definitions[static_cast<size_t>(action)].caption);
}

std::string conflict_caption(const vmod::Translator& translator, BindingConflict conflict, bool reset) {
    const auto action = action_caption(translator, conflict.action);
    if (conflict.action == conflict.other) {
        return translator.format("Choose different keys for {action}.", {{"action", action}});
    }
    const auto other = action_caption(translator, conflict.other);
    const auto page = [](Action value) -> std::string_view {
        return action_definitions[static_cast<size_t>(value)].group == ActionGroup::movement
            ? "Controls" : "Match Controls";
    };
    const bool crosses_pages = page(conflict.action) != page(conflict.other);
    const auto action_label = crosses_pages ? action + " (" + translator.text(page(conflict.action)) + ")" : action;
    const auto other_label = crosses_pages ? other + " (" + translator.text(page(conflict.other)) + ")" : other;
    return translator.format(reset ? "Reset blocked. {action} conflicts with {other}."
                                   : "{action} conflicts with {other}.",
        {{"action", action_label}, {"other", other_label}});
}

static_assert(controller_count == VMOD_BINDING_CONTROLLER_COUNT);
static_assert(std::ranges::all_of(xbox_buttons, [](const auto& button) {
    return vmod::controller_name(button.mask) == button.name;
}));

std::string binding_label(Binding binding, const vmod::Translator& translator) {
    const auto device = binding.controller == controller_count ? 0u : binding.controller + 1u;
    return vmod::binding_label({device, binding.code}, translator);
}

vmod_styled_menu_control label(std::string_view text, float x, float y, float width, float size, uint32_t flags = 0) {
    return {VMOD_MENU_LABEL, 0, vmod::view(text), x, y, width, 0, size, VMOD_MENU_ART_NONE, flags, 0};
}

vmod_styled_menu_control button(uint32_t action, std::string_view text, float x, float y, float width,
                                float height, float size, uint32_t art, bool enabled) {
    return {VMOD_MENU_BUTTON, action, vmod::view(text), x, y, width, height, size, art,
            enabled ? 0u : static_cast<uint32_t>(VMOD_MENU_DISABLED), 0};
}

}

Editor::~Editor() { close(); }

void Editor::open() noexcept {
    visible_ = true;
    display_page_ = false;
    spectator_.reset();
}

void Editor::show_display_page(bool value) noexcept {
    display_page_ = value;
    spectator_.reset();
}

void Editor::show_spectator(Action action) noexcept {
    spectator_ = action;
}

void Editor::close_spectator() noexcept {
    spectator_.reset();
}

void Editor::close() noexcept {
    if (std::exchange(visible_, false)) {
        api_.show_styled_menu_page(api_.context, nullptr);
    }
    command_.reset();
}

std::optional<EditCommand> Editor::poll() noexcept {
    return std::exchange(command_, std::nullopt);
}

vmod::Translator Editor::translator() const {
    return vmod::Translator(localization_, vmod::menu_language(api_));
}

std::string Editor::title() const {
    return translator().text("Controls");
}

void Editor::restore_defaults(Preferences& preferences) const noexcept {
    if (spectator_) {
        restore_display_defaults(preferences, *spectator_);
        return;
    }
    for (size_t index = 0; index < gameplay_count; ++index) {
        const auto& action = action_definitions[index];
        if ((action.group == ActionGroup::movement) != display_page_) preferences.bindings[index] = action.primary;
    }
    if (display_page_) {
        preferences.display_overrides = {};
        preferences.spectator_alternates = {};
    }
}

bool Editor::show(const Preferences& preferences, std::optional<BindingTarget> capture, Notice notice,
                  std::optional<BindingConflict> conflict) {
    if (!visible_) {
        return false;
    }

    const auto translator = this->translator();
    vmod_menu_surface surface{};
    if (api_.get_menu_surface(api_.context, &surface) != VMOD_OK || surface.width <= 0 || surface.height <= 0) {
        close();
        return false;
    }
    const auto scale = std::min(surface.width / 1360.f, surface.height / 768.f);
    const auto unit = scale / surface.width;
    const auto binding_height = std::min(52.f, .05f * surface.height / scale);
    const auto on = translator.text("On");
    const auto off = translator.text("Off");
    const auto toggle = [&](bool value) -> std::string_view { return value ? on : off; };
    std::string status;
    if (notice == Notice::idle) conflict = existing_conflict(preferences);
    if (conflict) {
        status = conflict_caption(translator, *conflict, notice == Notice::reset_conflict);
    } else if (notice == Notice::capture) {
        status = translator.text("Press a key or Xbox button");
    } else if (notice == Notice::save_failed) {
        status = translator.text("Could not save settings. Try again.");
    } else if (!preferences.enabled && !spectator_) {
        status = translator.text(display_page_ ? "Role bindings are inactive. HUD and spectator bindings are active."
                                                : "Movement bindings apply when Custom controls is on.");
    }
    const bool active = !capture;
    const auto back_caption = translator.text(active ? "Back" : "Cancel");
    const auto defaults_caption = translator.text(spectator_ ? "Reset this action" : "Reset page");
    const auto edit = [&](Edit action, std::string_view text, float x, float y, float width, float height,
                          float size, uint32_t art, bool enabled) {
        return button(static_cast<uint32_t>(action), text, x, y, width, height, size, art, enabled);
    };
    const auto label_gap = 24.f * unit;
    constexpr float binding_width = .17f;
    constexpr float caption_width = .23f;
    constexpr float left_heading_x = .265f;
    constexpr float right_heading_x = .735f;
    constexpr float left_button_x = .37f;
    constexpr float right_button_x = .84f;
    const auto first_heading_y = display_page_ ? .355f : .385f;
    constexpr float heading_to_row = .062f;
    const auto row_spacing = display_page_ ? .063f : .071f;
    constexpr float hud_heading_y = .600f;
    const auto row_label = [label_gap](std::string_view text, float button_x, float y, float size) {
        return label(text, button_x - (binding_width + caption_width) * .5f - label_gap,
                     y, caption_width, size, VMOD_MENU_ALIGN_RIGHT);
    };
    const auto match_controls = translator.text("Match Controls");
    const auto custom_controls = translator.text("Custom controls:");
    const auto background_input = translator.text("Input in background:");
    const auto movement_heading = translator.text(preferences.enabled ? "Movement" : "Movement (inactive)");
    const auto input_settings_heading = translator.text("Input Settings");
    const auto role_heading = translator.text(preferences.enabled ? "Role Actions" : "Role Actions (inactive)");
    const auto hud_heading = translator.text("Multiplayer HUD");
    const auto spectator_heading = translator.text("Spectator");
    std::vector<vmod_styled_menu_control> controls;

    const auto display = display_bindings(preferences);
    std::array<std::string, action_count> action_captions;
    std::array<std::string, action_count> binding_captions;
    const auto unassigned = translator.text("Unassigned");
    const auto add_binding_rows = [&](ActionGroup group, float button_x, float heading_y, float font_size) {
        auto y = heading_y + heading_to_row;
        for (const auto& action : action_definitions) {
            if (action.group != group) continue;
            const auto index = static_cast<size_t>(action.id);
            const auto [primary, alternate] = index < preferences.bindings.size()
                ? ActionBinding{preferences.bindings[index], unbound}
                : display[index - preferences.bindings.size()];
            auto& caption = binding_captions[index];
            if (capture == BindingTarget{action.id}) {
                caption = "...";
            } else if (!primary.code && !alternate.code) {
                caption = unassigned;
            } else {
                caption = binding_label(primary.code ? primary : alternate, translator);
                if (primary.code && alternate.code) caption += " / " + binding_label(alternate, translator);
            }
            action_captions[index] = translator.text(action.caption);
            controls.push_back(row_label(action_captions[index], button_x, y, font_size));
            controls.push_back(button(first_binding + static_cast<uint32_t>(action.id), caption,
                button_x, y, binding_width, binding_height, font_size, VMOD_MENU_ART_ACTION, active));
            y += row_spacing;
        }
    };
    std::array<std::string, 2> spectator_captions;
    const auto primary_heading = translator.text("Primary binding");
    const auto alternate_heading = translator.text("Alternate binding");
    const auto clear_caption = translator.text("Clear");
    if (spectator_) {
        const auto saved = spectator_bindings(preferences, *spectator_);
        const auto effective = display[static_cast<size_t>(*spectator_) - gameplay_count];
        constexpr std::array slots{BindingSlot::primary, BindingSlot::alternate};
        for (const auto slot : slots) {
            const auto index = static_cast<size_t>(slot);
            const bool primary = slot == BindingSlot::primary;
            const auto x = primary ? left_heading_x : right_heading_x;
            auto& caption = spectator_captions[index];
            if (capture == BindingTarget{*spectator_, slot}) {
                caption = "...";
            } else if (!saved[index].code) {
                caption = unassigned;
            } else {
                caption = binding_label(saved[index], translator);
                if (!effective[index].code) {
                    caption = translator.format("{binding} (conflict)", {{"binding", caption}});
                }
            }
            controls.push_back(label(primary ? primary_heading : alternate_heading, x, .39f, .40f, 31));
            controls.push_back(button(primary ? capture_primary : capture_alternate, caption, x, .48f, .26f,
                                      58, 28, VMOD_MENU_ART_ACTION, active));
            controls.push_back(button(primary ? clear_primary : clear_alternate, clear_caption, x, .59f, .18f,
                                      48, 24, VMOD_MENU_ART_ACTION, active && saved[index].code));
        }
    } else if (display_page_) {
        controls.push_back(label(role_heading, left_heading_x, first_heading_y, .42f, 31));
        controls.push_back(label(spectator_heading, right_heading_x, first_heading_y, .42f, 31));
        controls.push_back(label(hud_heading, left_heading_x, hud_heading_y, .42f, 31));
        add_binding_rows(ActionGroup::runner, left_button_x, first_heading_y, 26);
        add_binding_rows(ActionGroup::hunter, left_button_x, first_heading_y + row_spacing, 26);
        add_binding_rows(ActionGroup::hud, left_button_x, hud_heading_y, 24);
        add_binding_rows(ActionGroup::spectator, right_button_x, first_heading_y, 24);
    } else {
        const auto first_row_y = first_heading_y + heading_to_row;
        const auto second_row_y = first_row_y + row_spacing;
        controls.push_back(label(movement_heading, left_heading_x, first_heading_y, .42f, 31));
        controls.push_back(label(input_settings_heading, right_heading_x, first_heading_y, .42f, 31));
        add_binding_rows(ActionGroup::movement, left_button_x, first_heading_y, 30);
        controls.push_back(row_label(custom_controls, right_button_x, first_row_y, 27));
        controls.push_back(row_label(background_input, right_button_x, second_row_y, 27));
        controls.push_back(edit(Edit::enabled, toggle(preferences.enabled), right_button_x, first_row_y,
                                binding_width, binding_height, 28, VMOD_MENU_ART_ACTION, active));
        controls.push_back(edit(Edit::background, toggle(preferences.background), right_button_x, second_row_y,
                                binding_width, binding_height, 28, VMOD_MENU_ART_ACTION, active));
        controls.push_back(edit(Edit::display_page, match_controls, right_heading_x, first_row_y + 3 * row_spacing,
                                .31f, 58, 27, VMOD_MENU_ART_ACTION, active));
    }
    controls.push_back(label(status, .50f, .775f, .90f, 23));
    controls.push_back(edit(active ? Edit::back : Edit::cancel_capture, {},
                            .085f, .90f, 104 * unit, 104, 0, VMOD_MENU_ART_BACK, true));
    controls.push_back(label(back_caption, .22f, .90f, .20f, 34));
    controls.push_back(edit(Edit::defaults, {}, .915f, .90f, 104 * unit, 104, 0, VMOD_MENU_ART_FORWARD, active));
    controls.push_back(label(defaults_caption, .745f, .90f, .24f, 31));

    const auto page_title = spectator_ ? action_caption(translator, *spectator_)
        : display_page_ ? match_controls : translator.text("Controls");
    const vmod_styled_menu_page page{vmod::view(page_title), controls.data(), static_cast<uint32_t>(controls.size()),
                                     on_action, this, page_flags};
    if (api_.show_styled_menu_page(api_.context, &page) != VMOD_OK) {
        close();
        return false;
    }
    return true;
}

void Editor::choose(uint32_t action) noexcept {
    if (action == 0) {
        visible_ = false;
        command_ = EditCommand{Edit::closed};
        return;
    }
    if (action == static_cast<uint32_t>(VMOD_MENU_BACK)) {
        command_ = EditCommand{Edit::back};
        return;
    }
    if (action >= first_binding && action < first_binding + action_count) {
        const auto selected = static_cast<Action>(action - first_binding);
        command_ = EditCommand{selected >= Action::spectator_camera ? Edit::spectator : Edit::bind, {selected}};
        return;
    }
    if (spectator_ && action >= capture_primary && action <= clear_alternate) {
        const auto slot = action == capture_primary || action == clear_primary ? BindingSlot::primary : BindingSlot::alternate;
        command_ = EditCommand{action >= clear_primary ? Edit::clear_binding : Edit::bind, {*spectator_, slot}};
        return;
    }
    if (action <= static_cast<uint32_t>(Edit::back) && action != static_cast<uint32_t>(Edit::bind)) {
        command_ = EditCommand{static_cast<Edit>(action)};
    }
}

void VMOD_CALL Editor::on_action(void* context, uint32_t action, vmod_string) noexcept {
    static_cast<Editor*>(context)->choose(action);
}

}