#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <vmod/localization.hpp>
#include <vmod/sdk.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

#define CHECK(value) do { if (!(value)) { \
    std::cerr << __LINE__ << ": " << #value << '\n'; std::exit(EXIT_FAILURE); \
} } while (false)

constexpr uint32_t defaults_action = 3;
constexpr uint32_t cancel_capture = 4;
constexpr uint32_t open_match_controls = 7;
constexpr uint32_t back_action = 9;
constexpr uint32_t first_direction_binding = 10;
constexpr uint32_t down_binding = 12;
constexpr uint32_t shoot_binding = 14;
constexpr uint32_t crouch_binding = 15;
constexpr uint32_t match_ui_binding = 16;
constexpr uint32_t camera_binding = 18;
constexpr uint32_t spectator_left = 19;
constexpr uint32_t last_spectator_binding = 22;
constexpr uint32_t primary_binding = 23;
constexpr uint32_t alternate_binding = 24;
constexpr uint32_t clear_primary = 25;
constexpr uint32_t enabled_action = 1;

struct Host {
    bool inject_failure{};
    std::vector<std::string> diagnostics;
    vmod_event_callback frame = nullptr;
    void* mod = nullptr;
    vmod_input_sample input{};
    vmod_input_request request{};
    bool reject_sample = false;
    std::vector<std::pair<uint32_t, uint32_t>> routes;
    vmod_callback open_page = nullptr;
    vmod_menu_callback menu_action = nullptr;
    void* page_context = nullptr;
    std::string status;
    std::string page_title;
    std::string pending_settings;
    unsigned removed = 0;
    unsigned option_count = 0;
    uint32_t menu_input = 0;
    std::vector<vmod_action_binding> published;
    std::map<std::string, std::string, std::less<>> settings{{"up", "73"}, {"shoot", "xbox:2:RT"}, {"enabled", "true"}};
    bool save_enabled = false;
    bool reject_publication = false;
    std::string language = "eng";
    std::string title = "Controls";
    std::string display_title = "Match Controls";
    float width = 1360;
    float height = 768;
    std::vector<std::string> labels;
    std::map<uint32_t, std::string> button_captions;
    bool reject_page = false;
};

std::filesystem::path resource_root;

std::string_view string(vmod_string value) {
    return {value.data, value.size};
}

vmod_status VMOD_CALL get_setting(void* context, vmod_string key, char* output, uint32_t capacity, uint32_t* size) {
    const auto name = string(key);
    const auto& host = *static_cast<Host*>(context);
    const auto setting = host.settings.find(name);
    if (setting == host.settings.end()) {
        return VMOD_NOT_FOUND;
    }
    const auto& value = setting->second;
    *size = static_cast<uint32_t>(value.size() + 1);
    if (capacity < *size) {
        return VMOD_BUFFER_TOO_SMALL;
    }
    std::memcpy(output, value.c_str(), *size);
    return VMOD_OK;
}

vmod_status VMOD_CALL subscribe(void* context, uint32_t type, vmod_event_callback callback,
                                void* mod, vmod_token* token) {
    CHECK(type == VMOD_EVENT_FRAME);
    auto& host = *static_cast<Host*>(context);
    host.frame = callback;
    host.mod = mod;
    *token = 1;
    return VMOD_OK;
}

vmod_status VMOD_CALL add_button(void* context, vmod_string id, vmod_string label, vmod_callback callback,
                                 void* mod, vmod_token* token) {
    auto& host = *static_cast<Host*>(context);
    CHECK(string(id) == "controls" && string(label) == host.title);
    CHECK(mod == host.mod);
    host.open_page = callback;
    ++host.option_count;
    *token = 2;
    return VMOD_OK;
}

vmod_status VMOD_CALL remove(void* context, vmod_token token) {
    CHECK(token == 1 || token == 2);
    auto& host = *static_cast<Host*>(context);
    ++host.removed;
    if (token == 1) {
        host.frame = nullptr;
    }
    return VMOD_OK;
}

vmod_status VMOD_CALL sample(void* context, const vmod_input_request* request, vmod_input_sample* output) {
    auto& host = *static_cast<Host*>(context);
    if (host.inject_failure) throw std::runtime_error("Sample fault");
    host.request = *request;
    if (host.reject_sample) return VMOD_NOT_SUPPORTED;
    *output = host.input;
    for (size_t index = 0; index < std::size(output->keyboard); ++index) {
        output->keyboard[index] &= request->keyboard[index];
    }
    for (size_t index = 0; index < std::size(output->controllers); ++index) {
        if (!(request->controllers & (1u << index))) output->controllers[index] = 0;
    }
    return VMOD_OK;
}

vmod_status VMOD_CALL route(void* context, uint32_t mode, uint32_t actions) {
    if (static_cast<Host*>(context)->inject_failure) return VMOD_NOT_SUPPORTED;
    static_cast<Host*>(context)->routes.emplace_back(mode, actions);
    return VMOD_OK;
}

vmod_status VMOD_CALL save(void* context, vmod_string updates) {
    auto& host = *static_cast<Host*>(context);
    host.pending_settings = string(updates);
    if (!host.save_enabled) return VMOD_NOT_SUPPORTED;
    if (host.pending_settings == R"({"enabled":false})" || host.pending_settings == R"({"enabled":true})") {
        host.settings["enabled"] = host.pending_settings == R"({"enabled":true})" ? "true" : "false";
    } else {
        const auto parsed = vmod::parse_translations(host.pending_settings);
        CHECK(parsed.table);
        for (const auto& [name, value] : *parsed.table) host.settings[name] = value;
    }
    return VMOD_OK;
}

vmod_status VMOD_CALL surface(void* context, vmod_menu_surface* output) {
    const auto& host = *static_cast<Host*>(context);
    *output = {VMOD_MENU_SCREEN_OPTIONS, host.width, host.height, 0, 0, 0, 2};
    return VMOD_OK;
}

vmod_status VMOD_CALL show_page(void* context, const vmod_styled_menu_page* page) {
    auto& host = *static_cast<Host*>(context);
    if (page && host.reject_page) return VMOD_NOT_SUPPORTED;
    host.menu_action = page ? page->callback : nullptr;
    if (page) {
        host.page_title = string(page->title);
        CHECK(page->flags == (VMOD_MENU_LEGACY_FRAME | VMOD_MENU_NO_BACK | VMOD_MENU_CUSTOM_BACK));
        host.page_context = page->userdata;
        const auto controls = std::span(page->controls, page->count);
        const bool match = host.page_title == host.display_title;
        const bool main = host.page_title == host.title;
        const auto scale = std::min(host.width / 1360.f, host.height / 768.f);
        host.labels.clear();
        host.button_captions.clear();
        unsigned status_labels = 0;
        for (const auto& control : controls) {
            if (control.kind == VMOD_MENU_BUTTON) host.button_captions.emplace(control.action, string(control.text));
            CHECK(!(control.flags & VMOD_MENU_PRIMARY));
            CHECK(control.rgba == 0);
            if (control.kind == VMOD_MENU_LABEL) host.labels.emplace_back(string(control.text));
            CHECK(string(control.text).find("Control profile") == std::string_view::npos);
            if (control.action >= first_direction_binding && control.action <= crouch_binding) {
                CHECK(string(control.text).find('\n') == std::string_view::npos);
                CHECK(control.font_size >= 26 && control.height > 0);
            }
            if (control.kind == VMOD_MENU_BUTTON && control.y < .75f) {
                for (const auto& other : controls) {
                    if (other.kind != VMOD_MENU_BUTTON || other.action <= control.action
                        || std::abs(control.x - other.x) >= (control.width + other.width) * .5f) continue;
                    CHECK(std::abs(control.y - other.y) * host.height > (control.height + other.height) * scale * .5f);
                }
            }
            if (control.kind == VMOD_MENU_LABEL && control.y > .75f && control.y < .8f) {
                host.status = string(control.text);
                ++status_labels;
            }
        }
        CHECK(status_labels == 1);
        const auto menu_button = [&](uint32_t action) {
            return std::ranges::find_if(controls, [action](const auto& control) {
                return control.kind == VMOD_MENU_BUTTON && control.action == action;
            });
        };
        CHECK((menu_button(open_match_controls) != controls.end()) == main);
        for (auto action = first_direction_binding; action <= last_spectator_binding; ++action) {
            CHECK((menu_button(action) != controls.end()) == (action >= shoot_binding ? match : main));
        }
        if (match) {
            const auto crouch = menu_button(crouch_binding);
            const auto crouch_caption = host.language == "rus" ? "Пригнуться за бегуна" : "Runner crouch";
            CHECK(std::ranges::any_of(controls, [&](const auto& control) {
                return control.kind == VMOD_MENU_LABEL && control.y == crouch->y && control.x < crouch->x
                    && string(control.text) == crouch_caption;
            }));
            CHECK(crouch->y < menu_button(shoot_binding)->y);
        }
    }
    return VMOD_OK;
}

vmod_status VMOD_CALL resource_path(void*, vmod_string resource, char* output, uint32_t capacity, uint32_t* size) {
    const std::u8string_view relative(reinterpret_cast<const char8_t*>(resource.data), resource.size);
    const auto file = resource_root / std::filesystem::path(relative);
    if (!std::filesystem::is_regular_file(file)) return VMOD_NOT_FOUND;
    const auto text = file.u8string();
    *size = static_cast<uint32_t>(text.size() + 1);
    if (capacity < *size) return VMOD_BUFFER_TOO_SMALL;
    std::memcpy(output, text.c_str(), *size);
    return VMOD_OK;
}

vmod_status VMOD_CALL menu_language(void* context, char* output) {
    const auto& language = static_cast<Host*>(context)->language;
    CHECK(language.size() < 5);
    std::memset(output, 0, 5);
    std::memcpy(output, language.data(), language.size());
    return VMOD_OK;
}

void shipped_locales_cover_every_english_text() {
    std::vector<std::string> problems;
    const auto localization = vmod::Localization::load_directory(resource_root / "locales", problems);
    CHECK(problems.empty());
    const auto* english = localization.find_language("eng");
    CHECK(english && !english->empty());
    for (const auto& [source, text] : *english) CHECK(source == text);
    for (const auto& language : localization.language_codes()) {
        CHECK(vmod::language_coverage(localization, language).unknown.empty());
    }
    CHECK(vmod::language_coverage(localization, "rus").missing.empty());
}

void defaults_rearm_with_the_restored_key_held(vmod_api api, vmod_start_fn start, vmod_stop_fn stop) {
    Host host;
    host.settings.erase("enabled");
    api.context = &host;
    host.save_enabled = true;
    host.input.focused = host.input.playing = 1;
    const vmod_event event{sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1};
    const auto tick = [&] { host.frame(host.mod, &event); };
    CHECK(start(&api) == VMOD_OK);
    host.open_page(host.mod);
    tick();
    CHECK(host.request.controllers == (1u << 2));
    const auto w_mask = 1u << ('W' % 32);
    const auto i_mask = 1u << ('I' % 32);
    CHECK(!(host.request.keyboard['W' / 32] & w_mask));
    CHECK(host.request.keyboard['I' / 32] & i_mask);
    host.input.keyboard['W' / 32] |= w_mask;
    host.menu_action(host.page_context, 3, {});
    host.reject_page = true;
    tick();
    CHECK(host.settings.at("up") == "87" && host.settings.at("shoot") == "xbox:2:RT");
    CHECK(host.request.keyboard['W' / 32] & w_mask);
    CHECK(!(host.request.keyboard['I' / 32] & i_mask) && host.request.controllers == (1u << 2));
    CHECK(!host.menu_action && host.routes.back().second == 0);
    tick();
    CHECK(host.routes.back().second == 0);
    host.input.keyboard['W' / 32] &= ~w_mask;
    tick();
    host.input.keyboard['W' / 32] |= w_mask;
    tick();
    CHECK(host.routes.back().first == VMOD_INPUT_CUSTOM && host.routes.back().second == VMOD_INPUT_UP);
    stop();
}

void disabled_remapping_preserves_saved_role_keys_and_focus_rearming(vmod_api api, vmod_start_fn start, vmod_stop_fn stop) {
    Host host;
    api.context = &host;
    host.settings["enabled"] = "false";
    host.settings["crouch"] = "75";
    const auto saved = host.settings;
    host.input.focused = host.input.playing = 1;
    const vmod_event event{sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1};
    const auto tick = [&] { host.frame(host.mod, &event); };
    CHECK(start(&api) == VMOD_OK);
    tick();
    host.input.keyboard['E' / 32] = 1u << ('E' % 32);
    tick();
    CHECK((host.routes.back() == std::pair<uint32_t, uint32_t>{VMOD_INPUT_ALIASES, 0}));
    CHECK(host.settings == saved && host.pending_settings.empty());
    stop();

    host.settings["enabled"] = "true";
    CHECK(start(&api) == VMOD_OK);
    tick();
    CHECK((host.routes.back() == std::pair<uint32_t, uint32_t>{VMOD_INPUT_CUSTOM, 0}));
    host.input.keyboard['E' / 32] = 0;
    tick();
    host.input.keyboard['K' / 32] = 1u << ('K' % 32);
    tick();
    CHECK(host.routes.back().second == VMOD_INPUT_CROUCH);
    host.input.focused = 0;
    ++host.input.focus_generation;
    tick();
    CHECK(host.routes.back().second == 0);
    host.input.focused = 1;
    ++host.input.focus_generation;
    tick();
    CHECK(host.routes.back().second == 0);
    host.input.keyboard['K' / 32] = 0;
    tick();
    host.input.keyboard['K' / 32] = 1u << ('K' % 32);
    tick();
    CHECK(host.routes.back().second == VMOD_INPUT_CROUCH);
    CHECK(host.settings.at("crouch") == "75" && host.settings.at("shoot") == "xbox:2:RT");
    CHECK(host.pending_settings.empty());
    stop();
}

void capture_across_devices_uses_a_fresh_baseline(vmod_api api, vmod_start_fn start, vmod_stop_fn stop) {
    Host host;
    api.context = &host;
    host.save_enabled = true;
    host.input.focused = host.input.playing = 1;
    const vmod_event event{sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1};
    const auto tick = [&] { host.frame(host.mod, &event); };
    CHECK(start(&api) == VMOD_OK);
    host.open_page(host.mod);
    tick();
    host.input.controllers[3] = 0x1000;
    host.menu_action(host.page_context, 10, {});
    tick();
    CHECK(host.request.controllers == 15 && host.pending_settings.empty());
    host.reject_sample = true;
    tick();
    host.reject_sample = false;
    host.input.controllers[3] = 0x20000;
    tick();
    CHECK(host.button_captions.at(10) == "..." && host.pending_settings.empty());
    host.input.controllers[3] = 0;
    tick();
    host.input.controllers[3] = 0x20000;
    tick();
    CHECK(host.settings.at("up") == "xbox:3:RT" && host.button_captions.at(10) == "Xbox 4 RT");
    host.menu_action(host.page_context, static_cast<uint32_t>(VMOD_MENU_BACK), {});
    tick();
    CHECK(host.request.controllers == ((1u << 2) | (1u << 3)) && host.routes.back().second == 0);
    host.input.controllers[3] = 0;
    tick();
    host.input.controllers[3] = 0x20000;
    tick();
    CHECK(host.routes.back().second == VMOD_INPUT_UP);

    host.open_page(host.mod);
    tick();
    host.menu_action(host.page_context, 10, {});
    tick();
    ++host.input.focus_generation;
    const auto n_mask = 1u << ('N' % 32);
    host.input.keyboard['N' / 32] |= n_mask;
    tick();
    CHECK(host.settings.at("up") == "xbox:3:RT" && host.button_captions.at(10) == "...");
    host.input.keyboard['N' / 32] &= ~n_mask;
    tick();
    host.input.keyboard['N' / 32] |= n_mask;
    tick();
    CHECK(host.settings.at("up") == "78" && host.button_captions.at(10) == "N");
    stop();
}

void controller_captions_cover_every_button(vmod_api api, vmod_start_fn start, vmod_stop_fn stop) {
    Host host;
    api.context = &host;
    const vmod_event event{sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1};
    for (const auto* name : {"A", "B", "Back", "DPadDown", "DPadLeft", "DPadRight", "DPadUp", "LB",
                            "LS", "LT", "RB", "RS", "RT", "Start", "X", "Y"}) {
        host.settings["shoot"] = std::string("xbox:0:") + name;
        CHECK(start(&api) == VMOD_OK);
        host.open_page(host.mod);
        host.frame(host.mod, &event);
        host.menu_action(host.page_context, open_match_controls, {});
        host.frame(host.mod, &event);
        const auto shoot = host.button_captions.find(shoot_binding);
        CHECK(shoot != host.button_captions.end() && shoot->second == std::string("Xbox 1 ") + name);
        stop();
    }
}

}

int wmain(int argc, wchar_t* argv[]) {
    CHECK(argc == 3);
    resource_root = argv[2];
    shipped_locales_cover_every_english_text();
    const auto library = LoadLibraryW(argv[1]);
    CHECK(library);
    const auto start = reinterpret_cast<vmod_start_fn>(GetProcAddress(library, "vmod_start"));
    const auto stop = reinterpret_cast<vmod_stop_fn>(GetProcAddress(library, "vmod_stop"));
    CHECK(start && stop);

    Host host;
    vmod_api api{};
    api.abi_version = VMOD_ABI_VERSION;
    api.size = offsetof(vmod_api, sample_input);
    api.capabilities = VMOD_CAP_GAME_UI;
    CHECK(start(&api) == VMOD_NOT_SUPPORTED);
    api.size = sizeof(api);
    api.capabilities |= VMOD_CAP_MENU_LAYOUT | VMOD_CAP_INPUT | VMOD_CAP_SAVE_SETTINGS
        | VMOD_CAP_STYLED_MENU | VMOD_CAP_INPUT_BINDINGS;
    api.publish_input_bindings = [](void* context, const vmod_action_binding* bindings, uint32_t count) -> vmod_status {
        auto& host = *static_cast<Host*>(context);
        if (host.reject_publication) return VMOD_NOT_SUPPORTED;
        host.published.assign(bindings, bindings + count);
        return VMOD_OK;
    };
    api.context = &host;
    api.get_setting = get_setting;
    api.subscribe = subscribe;
    api.remove = remove;
    api.log = [](void* context, vmod_string text) -> vmod_status {
        static_cast<Host*>(context)->diagnostics.emplace_back(string(text));
        return VMOD_OK;
    };
    api.sample_input = sample;
    api.route_input = route;
    api.save_settings = save;
    api.add_options_button = add_button;
    api.register_menu_art = [](void*, const vmod_menu_artwork* image, uint32_t* output) -> vmod_status {
        CHECK(string(image->resource) == "ui/controls.png");
        *output = VMOD_MENU_ART_RESOURCE;
        return VMOD_OK;
    };
    api.add_menu_entry = [](void* context, const vmod_menu_entry* entry, vmod_callback callback, void* data, vmod_token* token) -> vmod_status {
        CHECK(entry->screen == VMOD_MENU_SCREEN_OPTIONS && entry->position == 0 && entry->artwork == VMOD_MENU_ART_RESOURCE);
        return add_button(context, entry->id, entry->label, callback, data, token);
    };
    api.set_menu_input = [](void* context, uint32_t value) -> vmod_status {
        if (static_cast<Host*>(context)->inject_failure) return VMOD_NOT_SUPPORTED;
        static_cast<Host*>(context)->menu_input = value;
        return VMOD_OK;
    };
    api.show_styled_menu_page = show_page;
    api.get_menu_surface = surface;
    api.resource_path = resource_path;
    auto missing_api = api;
    missing_api.size = offsetof(vmod_api, set_menu_input);
    CHECK(start(&missing_api) == VMOD_NOT_SUPPORTED);
    missing_api = api;
    missing_api.capabilities &= ~static_cast<uint64_t>(VMOD_CAP_MENU_LAYOUT);
    missing_api.capabilities |= VMOD_CAP_OPTIONS_UI;
    CHECK(start(&missing_api) == VMOD_NOT_SUPPORTED);
    missing_api = api;
    missing_api.add_menu_entry = nullptr;
    CHECK(start(&missing_api) == VMOD_NOT_SUPPORTED);
    missing_api = api;
    missing_api.get_menu_surface = nullptr;
    CHECK(start(&missing_api) == VMOD_NOT_SUPPORTED);
    CHECK(!host.frame && !host.option_count);
    CHECK(start(&api) == VMOD_OK);
    CHECK(host.option_count == 1 && host.frame && host.routes.back().first == VMOD_INPUT_ALIASES);
    CHECK(host.published.size() == 7);
    CHECK(host.published[0].primary.code == VK_TAB && host.published[1].primary.code == VK_LSHIFT);
    CHECK(host.published[2].primary.code == 'V' && host.published[3].alternate.code == 'A');

    vmod_event event{sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1};
    host.diagnostics.clear();
    host.inject_failure = true;
    for (int repeat = 0; repeat < 100; ++repeat) host.frame(host.mod, &event);
    CHECK(host.diagnostics.size() == 3);
    CHECK(host.diagnostics[0].find("Sample fault") != std::string::npos);
    CHECK(host.diagnostics[1].find("route_input") != std::string::npos);
    CHECK(host.diagnostics[2].find("set_menu_input") != std::string::npos);
    host.inject_failure = false;
    host.input.playing = host.input.focused = 1;
    host.frame(host.mod, &event);
    CHECK(host.routes.back().first == VMOD_INPUT_CUSTOM && host.routes.back().second == 0);
    host.input.keyboard['I' / 32] = 1u << ('I' % 32);
    host.input.keyboard['E' / 32] |= 1u << ('E' % 32);
    host.input.controllers[2] = 0x20000;
    host.frame(host.mod, &event);
    CHECK(host.routes.back().second == (VMOD_INPUT_UP | VMOD_INPUT_SHOOT | VMOD_INPUT_CROUCH));
    host.input.focused = 0;
    host.frame(host.mod, &event);
    CHECK(host.routes.back().second == 0);
    host.input.focused = 1;
    host.frame(host.mod, &event);
    CHECK(host.routes.back().second == 0);
    host.input.keyboard['I' / 32] = 0;
    host.frame(host.mod, &event);
    host.input.keyboard['I' / 32] = 1u << ('I' % 32);
    host.frame(host.mod, &event);
    CHECK(host.routes.back().second == VMOD_INPUT_UP);
    host.input.keyboard['E' / 32] |= 1u << ('E' % 32);
    host.frame(host.mod, &event);
    CHECK(host.routes.back().second == (VMOD_INPUT_UP | VMOD_INPUT_CROUCH));
    ++host.input.focus_generation;
    host.frame(host.mod, &event);
    CHECK(host.routes.back().second == 0);
    host.input.playing = 0;
    host.frame(host.mod, &event);
    CHECK(host.routes.back().first == VMOD_INPUT_ALIASES);

    const auto tick = [&] { host.frame(host.mod, &event); };
    const auto select = [&](auto action) {
        CHECK(host.menu_action);
        host.menu_action(host.page_context, static_cast<uint32_t>(action), {});
        tick();
    };
    const auto press = [&](uint32_t key) {
        host.input.keyboard[key / 32] |= 1u << (key % 32);
        tick();
        host.input.keyboard[key / 32] &= ~(1u << (key % 32));
        tick();
    };
    const auto bind = [&](uint32_t action, uint32_t key) {
        select(action);
        CHECK(host.status == "Press a key or Xbox button");
        CHECK(host.request.controllers == 15);
        press(key);
    };

    std::ranges::fill(host.input.keyboard, 0u);
    std::ranges::fill(host.input.controllers, 0u);
    host.open_page(host.mod);
    tick();
    CHECK(host.menu_action && host.page_title == "Controls" && host.status.empty());
    const auto navigation_keys = (1u << (VK_UP % 32)) | (1u << (VK_DOWN % 32));
    CHECK(!(host.request.keyboard[VK_UP / 32] & navigation_keys));
    press(VK_DOWN);
    press(VK_UP);
    CHECK(host.page_title == "Controls" && host.status.empty() && host.pending_settings.empty());
    bind(first_direction_binding, 'J');
    CHECK(host.pending_settings == R"({"up":"74"})");
    CHECK(host.status == "Could not save settings. Try again.");
    host.save_enabled = true;

    const auto before_duplicate = host.settings;
    bind(down_binding, 'I');
    CHECK(host.status == "Up conflicts with Down." && host.settings == before_duplicate);
    bind(down_binding, VK_LSHIFT);
    CHECK(host.published[1].primary.code == VK_RSHIFT);
    bind(down_binding, 'S');
    bind(first_direction_binding, 'Q');
    CHECK(host.settings.at("up") == "81");

    select(open_match_controls);
    CHECK(host.page_title == "Match Controls");
    const auto before_role_reset = host.settings;
    select(defaults_action);
    CHECK(host.status == "Reset blocked. Up (Controls) conflicts with Hunter shoot (Match Controls)."
        && host.settings == before_role_reset);

    bind(match_ui_binding, VK_F8);
    CHECK(host.published[0].primary.code == VK_F8);
    select(back_action);
    CHECK(host.page_title == "Controls");
    bind(first_direction_binding, VK_TAB);
    select(open_match_controls);
    const auto before_hud_reset = host.settings;
    select(defaults_action);
    CHECK(host.status == "Reset blocked. Up (Controls) conflicts with Show match UI (Match Controls)."
        && host.settings == before_hud_reset);
    CHECK(host.published[0].primary.code == VK_F8);

    select(VMOD_MENU_BACK);
    select(defaults_action);
    CHECK(host.settings.at("up") == "87" && host.published[0].primary.code == VK_F8);
    select(open_match_controls);
    select(defaults_action);
    CHECK(host.settings.at("shoot") == "81" && host.published[0].primary.code == VK_TAB);

    select(camera_binding);
    CHECK(host.page_title == "Toggle camera");
    select(primary_binding);
    press(VK_ESCAPE);
    CHECK(host.status == "Press a key or Xbox button");
    select(cancel_capture);
    CHECK(host.page_title == "Toggle camera" && host.status.empty());
    bind(primary_binding, 'J');
    CHECK(host.published[2].primary.code == 'J');
    select(VMOD_MENU_BACK);
    CHECK(host.page_title == "Match Controls");

    select(spectator_left);
    CHECK(host.page_title == "Left / previous");
    bind(primary_binding, VK_F7);
    CHECK(host.published[3].primary.code == VK_F7 && host.published[3].alternate.code == 'A');
    CHECK(host.pending_settings == R"({"spectator-left":"118","spectator-left-alternate":"65"})");
    bind(alternate_binding, VK_F9);
    CHECK(host.published[3].primary.code == VK_F7 && host.published[3].alternate.code == VK_F9);
    const auto before_same_row = host.settings;
    bind(alternate_binding, VK_F7);
    CHECK(host.status == "Choose different keys for Left / previous." && host.settings == before_same_row);
    select(clear_primary);
    CHECK(host.published[3].primary.code == 0 && host.published[3].alternate.code == VK_F9);
    select(defaults_action);
    CHECK(host.published[3].primary.code == VK_LEFT && host.published[3].alternate.code == 'A');
    CHECK(host.published[2].primary.code == 'J');

    select(VMOD_MENU_BACK);
    bind(crouch_binding, 'K');
    CHECK(host.settings.at("crouch") == "75");
    select(VMOD_MENU_BACK);
    select(enabled_action);
    CHECK(host.settings.at("enabled") == "false");
    CHECK(std::ranges::find(host.labels, "Movement (inactive)") != host.labels.end());
    bind(first_direction_binding, VK_F12);
    CHECK(host.settings.at("up") == "123" && host.published[2].primary.code == 'J');
    select(open_match_controls);
    CHECK(std::ranges::find(host.labels, "Role Actions (inactive)") != host.labels.end());
    CHECK(host.status == "Role bindings are inactive. HUD and spectator bindings are active.");
    select(VMOD_MENU_BACK);
    select(enabled_action);
    CHECK(host.settings.at("enabled") == "true");
    select(defaults_action);
    CHECK(host.settings.at("up") == "87");
    host.settings["spectator-left"] = "117";
    host.settings.erase("spectator-left-alternate");
    host.settings["down"] = "87";
    stop();
    CHECK(!host.frame && !host.menu_action && host.removed == 2);
    host.reject_publication = true;
    host.published.clear();
    CHECK(start(&api) == VMOD_OK);
    CHECK(host.frame && host.published.empty());
    host.input.playing = 1;
    host.frame(host.mod, &event);
    CHECK(host.routes.back().first == VMOD_INPUT_CUSTOM);
    stop();
    host.reject_publication = false;
    CHECK(start(&api) == VMOD_OK);
    CHECK(host.published[2].primary.code == 'J');
    CHECK(host.published[3].primary.code == VK_F6 && host.published[3].alternate.code == 0);
    tick();
    press('W');
    host.input.keyboard['W' / 32] |= 1u << ('W' % 32);
    tick();
    CHECK(host.routes.back().second == VMOD_INPUT_UP);
    host.input.keyboard['W' / 32] = 0;
    stop();
    host.settings.erase("down");
    host.language = "rus";
    host.width = 960;
    host.height = 720;
    host.title = "Управление";
    host.display_title = "Управление в матче";
    host.input.playing = 0;
    api.get_menu_language = menu_language;
    CHECK(start(&api) == VMOD_OK);
    host.open_page(host.mod);
    host.frame(host.mod, &event);
    CHECK(host.page_title == "Управление" && host.status.empty());
    host.menu_action(host.page_context, open_match_controls, {});
    host.frame(host.mod, &event);
    CHECK(host.page_title == "Управление в матче");
    stop();
    host.language = "chi1";
    host.title = "操作設定";
    CHECK(start(&api) == VMOD_OK);
    stop();
    defaults_rearm_with_the_restored_key_held(api, start, stop);
    disabled_remapping_preserves_saved_role_keys_and_focus_rearming(api, start, stop);
    capture_across_devices_uses_a_fresh_baseline(api, start, stop);
    controller_captions_cover_every_button(api, start, stop);
    CHECK(FreeLibrary(library));
}