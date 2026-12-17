#pragma once

#include "debug_route_driver.hpp"
#include <map>

namespace controls {

class DebugCompanion final {
public:
    explicit DebugCompanion(const vmod_api& api) : api_(api) {
        if (!session_.enabled()) return;
        std::ifstream input(vmod::DebugSession::environment(L"VECTOR_DEBUG_ROUTES"));
        const auto catalog = nlohmann::json::parse(input);
        for (const auto& [level, route] : catalog.at("routes").items()) {
            RouteDriver driver;
            driver.configure(route);
            routes_.emplace(level, std::move(driver));
        }
        if (routes_.empty()) throw std::runtime_error("The personal debug route pool is empty");
    }

    bool enabled() const noexcept { return session_.enabled(); }

    uint32_t update(const vmod_input_sample& input, bool editing) {
        vmod_scene_frame frame{};
        if (api_.get_scene_frame(api_.context, &frame) != VMOD_OK) return 0;
        const auto stamp = session_.now();
        if (stamp >= next_state_) {
            next_state_ = stamp + 150;
            state_ = session_.read("state/client-" + std::to_string(session_.slot()) + "-multiplayer.json");
        }
        const auto game = state_.value("game", vmod::DebugSession::Json::object());
        const auto activity = game.value("activity", 0u);
        const bool active = input.playing && !editing && state_.value("native_selection", 0u) < 5
            && (activity == 1 || game.value("running", false));
        const bool driving = active && !input.focused;
        const auto mode = input.focused ? "human" : active ? "bot" : "idle";
        if (mode_ != mode || generation_ != frame.generation) {
            mode_ = mode;
            generation_ = frame.generation;
            session_.emit("control_owner", {{"owner", mode_}, {"generation", generation_}, {"focus_generation", input.focus_generation}});
        }
        const auto level = std::string(frame.level, strnlen(frame.level, sizeof(frame.level)));
        const auto route = routes_.find(level);
        uint32_t actions = route == routes_.end() ? 0u : route->second.update(api_, active, driving, *this);
        if (driving && frame.state == VMOD_SCENE_PLAYING && game.value("role", "runner") == "hunter" && route != routes_.end()) {
            vmod_scene_actor actor{};
            constexpr double ability_runway = 1500.;
            if (stamp >= next_ability_ && route->second.has_clear_runway(ability_runway)
                && api_.get_scene_actor(api_.context, &actor) == VMOD_OK && actor.run_window && actor.direction > 0) {
                next_ability_ = stamp + 3500;
                ability_until_ = stamp + 100;
                session_.emit("hunter_ability_input", {{"actions", static_cast<uint32_t>(VMOD_INPUT_SHOOT)}, {"runway", ability_runway}, {"tick", frame.elapsed_ticks}});
            }
            if (stamp < ability_until_) actions |= VMOD_INPUT_SHOOT;
        }
        if (!driving) { actions = 0; ability_until_ = 0; }
        if (actions != previous_actions_) {
            session_.emit("routed_input", {{"actions", actions}, {"previous", previous_actions_}, {"focused", input.focused},
                {"generation", frame.generation}, {"tick", frame.elapsed_ticks}, {"active", active}});
            previous_actions_ = actions;
        }
        return actions;
    }

    void emit(std::string_view event, const nlohmann::json& value) {
        session_.emit(event, vmod::DebugSession::Json::parse(value.dump()));
    }

private:
    const vmod_api& api_;
    vmod::DebugSession session_{"controls"};
    std::map<std::string, RouteDriver> routes_;
    vmod::DebugSession::Json state_ = vmod::DebugSession::Json::object();
    std::string mode_;
    uint64_t next_state_{}, generation_{}, next_ability_{}, ability_until_{};
    uint32_t previous_actions_{};
};

}