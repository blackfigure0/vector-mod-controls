#include <cstdio>
#include <exception>
#include "editor.hpp"
#include "router.hpp"
#ifdef VECTOR_PERSONAL_DEBUG
#include "debug_companion.hpp"
#endif

#include <algorithm>
#include <bit>
#include <chrono>
#include <memory>

namespace controls {
namespace {

constexpr auto capabilities = VMOD_CAP_INPUT | VMOD_CAP_SAVE_SETTINGS | VMOD_CAP_MENU_LAYOUT | VMOD_CAP_STYLED_MENU;

static_assert(bit(Action::up) == VMOD_INPUT_UP && bit(Action::left) == VMOD_INPUT_LEFT);
static_assert(bit(Action::down) == VMOD_INPUT_DOWN && bit(Action::right) == VMOD_INPUT_RIGHT);
static_assert(bit(Action::shoot) == VMOD_INPUT_SHOOT);
static_assert(bit(Action::crouch) == VMOD_INPUT_CROUCH);

vmod_input_request input_request(const Bindings& bindings, bool custom, bool capturing) noexcept {
    vmod_input_request request{};
    if (capturing) {
        std::ranges::fill(request.keyboard, ~uint32_t{0});
        request.keyboard[0] &= ~uint32_t{1};
        request.controllers = (1u << controller_count) - 1u;
    } else if (custom) {
        for (const auto binding : bindings) {
            if (!binding.code) continue;
            if (binding.controller == controller_count) {
                request.keyboard[binding.code / 32] |= 1u << (binding.code % 32);
            } else {
                request.controllers |= 1u << binding.controller;
            }
        }
    }
    return request;
}

Snapshot snapshot(const vmod_input_sample& sample) noexcept {
    Snapshot result{};
    for (size_t index = 0; index < std::size(sample.keyboard); ++index) {
        auto keys = sample.keyboard[index];
        while (keys) {
            result.keys[index * 32 + std::countr_zero(keys)] = true;
            keys &= keys - 1;
        }
    }
    std::copy_n(sample.controllers, result.controllers.size(), result.controllers.begin());
    return result;
}

class Mod final {
public:
    explicit Mod(const vmod_api& api)
        : api_(api), preferences_(load_preferences(api)), bindings_(gameplay_bindings(preferences_)),
          localization_(vmod::load_localization(api)), editor_(api, localization_) {}

    vmod_status start() {
        vmod_token token = 0;
        auto status = api_.subscribe(api_.context, VMOD_EVENT_FRAME, on_frame, this, &token);
        if (status != VMOD_OK) {
            return status;
        }
        frame_ = vmod::Registration(api_, token);

        const auto id = vmod::view("controls");
        const auto title = editor_.title();
        const auto label = vmod::view(title);
        uint32_t artwork{};
        const vmod_menu_artwork image{vmod::view("ui/controls.png"), 166, 166};
        status = api_.register_menu_art(api_.context, &image, &artwork);
        if (status != VMOD_OK) return status;
        const vmod_menu_entry entry{VMOD_MENU_SCREEN_OPTIONS, 0, id, label, artwork};
        status = api_.add_menu_entry(api_.context, &entry, open_editor, this, &token);
        if (status != VMOD_OK) {
            return status;
        }
        options_ = vmod::Registration(api_, token);
        if (publish_bindings() != VMOD_OK) log("Unable to publish Vector Controls bindings.");
        return api_.route_input(api_.context, VMOD_INPUT_ALIASES, 0);
    }

private:
    static void VMOD_CALL on_frame(void* context, const vmod_event* event) noexcept {
        const auto self = static_cast<Mod*>(context);
        try {
            self->tick(event->generation);
            self->frame_failed_ = false;
        } catch (const std::exception& error) {
            self->recover_frame(error.what());
        } catch (...) {
            self->recover_frame("Unknown exception");
        }
    }

    void release_input() noexcept {
        const auto check = [&](auto operation, const char* name, bool& failed) {
            vmod_status status = VMOD_START_FAILED;
            const char* detail = nullptr;
            try {
                status = operation();
            } catch (const std::exception& error) {
                if (!failed) log(error.what());
                detail = "exception";
            } catch (...) {
                detail = "unknown exception";
            }
            if (status != VMOD_OK && !failed) {
                char message[160]{};
                std::snprintf(message, sizeof(message), "Vector Controls %s release failed (%d) %s",
                              name, static_cast<int>(status), detail ? detail : "");
                log(message);
            }
            failed = status != VMOD_OK;
        };
        check([&] { return api_.route_input(api_.context, VMOD_INPUT_ALIASES, 0); }, "route_input", route_release_failed_);
        check([&] { return api_.set_menu_input(api_.context, 0); }, "set_menu_input", menu_release_failed_);
    }

    void recover_frame(const char* detail) noexcept {
        if (!frame_failed_) {
            char message[384]{};
            std::snprintf(message, sizeof(message), "Vector Controls frame failed (%s)", detail);
            log(message);
            frame_failed_ = true;
        }
        capture_.cancel();
        editor_.close();
        router_.rearm();
        release_input();
    }

    static void VMOD_CALL open_editor(void* context) noexcept {
        static_cast<Mod*>(context)->open_requested_ = true;
    }

    void log(std::string_view message) const noexcept {
        if (api_.log) {
            api_.log(api_.context, vmod::view(message));
        }
    }

    void refresh_editor(Notice notice = Notice::idle, std::optional<BindingConflict> conflict = std::nullopt) {
        if (!editor_.show(preferences_, capture_.action(), notice, conflict)) {
            capture_.cancel();
            log("Unable to show the Vector Controls page.");
        }
    }

    vmod_status publish_bindings() const noexcept {
        if (!vmod::supports(&api_, VMOD_CAP_INPUT_BINDINGS) || !api_.publish_input_bindings) return VMOD_OK;
        const auto bindings = display_bindings(preferences_);
        std::array<vmod_action_binding, display_count> published;
        const auto encode = [](Binding binding) -> vmod_input_binding {
            return {binding.controller == controller_count ? 0u : binding.controller + 1u, binding.code};
        };
        for (size_t index = 0; index < bindings.size(); ++index) {
            published[index] = {encode(bindings[index][0]), encode(bindings[index][1])};
        }
        return api_.publish_input_bindings(api_.context, published.data(), static_cast<uint32_t>(published.size()));
    }

    void change_preferences(const Preferences& updated, bool resetting = false) {
        if (const auto conflict = new_conflict(preferences_, updated)) {
            refresh_editor(resetting ? Notice::reset_conflict : Notice::conflict, conflict);
            return;
        }
        if (!save_changes(api_, preferences_, updated)) {
            refresh_editor(Notice::save_failed);
            return;
        }
        preferences_ = load_preferences(api_);
        bindings_ = gameplay_bindings(preferences_);
        if (publish_bindings() != VMOD_OK) log("Unable to publish Vector Controls bindings.");
        router_.rearm();
        refresh_editor();
    }

    void edit(const EditCommand& command) {
        auto kind = command.kind;
        if (kind == Edit::back) {
            if (capture_.active()) kind = Edit::cancel_capture;
            else if (editor_.spectator_page()) {
                editor_.close_spectator();
                refresh_editor();
                return;
            } else {
                kind = editor_.display_page() ? Edit::main_page : Edit::closed;
            }
        }
        if (kind == Edit::closed) {
            capture_.cancel();
            editor_.close();
            router_.rearm();
            return;
        }
        if (kind == Edit::cancel_capture) {
            capture_.cancel();
            refresh_editor();
            return;
        }
        if (kind == Edit::display_page || kind == Edit::main_page) {
            editor_.show_display_page(kind == Edit::display_page);
            refresh_editor();
            return;
        }
        if (kind == Edit::spectator) {
            editor_.show_spectator(command.target.action);
            refresh_editor();
            return;
        }
        if (kind == Edit::bind) {
            capture_.begin(command.target);
            router_.rearm();
            refresh_editor(Notice::capture);
            return;
        }
        auto updated = preferences_;
        switch (kind) {
        case Edit::enabled: updated.enabled = !updated.enabled; break;
        case Edit::background: updated.background = !updated.background; break;
        case Edit::defaults: editor_.restore_defaults(updated); break;
        case Edit::clear_binding: assign_binding(updated, command.target, unbound); break;
        default: return;
        }
        change_preferences(updated, kind == Edit::defaults);
    }

    static uint32_t actions_down(const Bindings& bindings, const Snapshot& input) noexcept {
        constexpr uint32_t first_arrow_key = 0x25;
        constexpr uint32_t last_arrow_key = 0x28;
        uint32_t result = 0;
        for (size_t index = 0; index < bindings.size(); ++index) {
            const auto binding = bindings[index];
            if (binding.controller == controller_count && binding.code >= first_arrow_key && binding.code <= last_arrow_key) continue;
            if (is_down(input, binding)) result |= bit(action_definitions[index].id);
        }
        return result;
    }

    void tick(uint64_t generation) {
        if (std::exchange(open_requested_, false)) {
            editor_.open();
            router_.rearm();
            refresh_editor();
        }
        if (generation != generation_) {
            generation_ = generation;
            router_.rearm();
        }

        if (const auto command = editor_.poll()) edit(*command);
        const auto request = input_request(bindings_, preferences_.enabled, capture_.active());
        vmod_input_sample raw{};
        if (api_.sample_input(api_.context, &request, &raw) != VMOD_OK) {
            capture_.reset_baseline();
            router_.rearm();
            release_input();
            return;
        }
        const auto input = snapshot(raw);
        if (focus_generation_ != raw.focus_generation) {
            focus_generation_ = raw.focus_generation;
            capture_.reset_baseline();
            if (!preferences_.background) {
                router_.rearm();
            }
        }
        if (const auto binding = capture_.update(input, editor_.visible() && raw.focused)) {
            const auto [target, value] = *binding;
            auto updated = preferences_;
            assign_binding(updated, target, value);
            change_preferences(updated);
        }
        const auto menu_actions = preferences_.enabled && raw.focused && !raw.playing && !editor_.visible()
            ? actions_down(bindings_, input) : 0u;
        api_.set_menu_input(api_.context, menu_actions);
        const bool custom = preferences_.enabled && raw.playing;
        const bool usable = custom && !editor_.visible() && (raw.focused || preferences_.background);
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch());
        auto actions = router_.update(bindings_, input, usable, now);
#ifdef VECTOR_PERSONAL_DEBUG
        if (debug_companion_.enabled()) {
            const auto automated = debug_companion_.update(raw, editor_.visible());
            if (!raw.focused) {
                const auto status = api_.route_input(api_.context, VMOD_INPUT_CUSTOM_BACKGROUND, automated);
                if (status != VMOD_OK) log("Personal debug input routing failed.");
                return;
            }
        }
#endif
        const auto custom_mode = preferences_.background ? VMOD_INPUT_CUSTOM_BACKGROUND : VMOD_INPUT_CUSTOM;
        const auto status = api_.route_input(api_.context, custom ? custom_mode : VMOD_INPUT_ALIASES, actions);
        if (status != VMOD_OK && !routing_failed_) {
            log("Unable to route Vector Controls input.");
        }
        routing_failed_ = status != VMOD_OK;
    }

    const vmod_api& api_;
    Preferences preferences_;
    Bindings bindings_;
    Capture capture_;
    Router router_;
    vmod::Localization localization_;
    Editor editor_;
#ifdef VECTOR_PERSONAL_DEBUG
    DebugCompanion debug_companion_{api_};
#endif
    vmod::Registration frame_;
    vmod::Registration options_;
    uint64_t generation_ = 0;
    uint32_t focus_generation_ = 0;
    bool open_requested_ = false;
    bool routing_failed_ = false;
    bool frame_failed_{}, route_release_failed_{}, menu_release_failed_{};
};

Mod* mod = nullptr;

}
}

extern "C" vmod_status VMOD_CALL vmod_start(const vmod_api* api) noexcept {
    using namespace controls;
    if (!vmod::supports(api, capabilities) || !api->register_menu_art || !api->add_menu_entry || !api->set_menu_input
        || !api->get_setting || !api->save_settings
        || !api->route_input || !api->sample_input || !api->subscribe || !api->remove
        || !api->show_styled_menu_page || !api->get_menu_surface) {
        return VMOD_NOT_SUPPORTED;
    }
    if (mod) {
        return VMOD_DUPLICATE;
    }
    try {
        auto instance = std::make_unique<Mod>(*api);
        if (const auto status = instance->start(); status != VMOD_OK) {
            return status;
        }
        mod = instance.release();
        return VMOD_OK;
    } catch (...) {
        return VMOD_START_FAILED;
    }
}

extern "C" void VMOD_CALL vmod_stop() noexcept {
    delete std::exchange(controls::mod, nullptr);
}