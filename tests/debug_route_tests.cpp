#include "debug_route_driver.hpp"

#include <cstdlib>
#include <iostream>

#define CHECK(value) do { if (!(value)) { std::cerr << __LINE__ << ": " << #value << '\n'; std::exit(EXIT_FAILURE); } } while (false)

namespace {

struct Game {
    vmod_scene_frame frame{};
    vmod_scene_actor actor{};

    static vmod_status VMOD_CALL scene(void* context, vmod_scene_frame* output) {
        *output = static_cast<Game*>(context)->frame;
        return VMOD_OK;
    }

    static vmod_status VMOD_CALL player(void* context, vmod_scene_actor* output) {
        *output = static_cast<Game*>(context)->actor;
        return VMOD_OK;
    }

    void emit(std::string_view, const nlohmann::json&) {}
};

nlohmann::json route(bool omit = false) {
    return {{"level", "DOWNTOWN_STORY_02.xml"}, {"trace", false}, {"regions", nlohmann::json::array({
        {{"id", "jump"}, {"key", VMOD_INPUT_UP}, {"rect", {1000., -100., 100., 200.}}, {"omit", omit}}
    })}};
}

}

int main() {
    controls::RouteDriver driver;
    driver.configure(route());
    Game game;
    game.frame.generation = 1;
    game.frame.state = VMOD_SCENE_PLAYING;
    std::ranges::copy(std::string_view("DOWNTOWN_STORY_02.xml"), game.frame.level);
    game.actor.contact_count = 1;
    vmod_api api{};
    api.context = &game;
    api.get_scene_frame = Game::scene;
    api.get_scene_actor = Game::player;
    const auto sample = [&](double x, bool driving = false) {
        ++game.frame.elapsed_ticks;
        game.actor.contacts[0].x = x;
        return driver.update(api, true, driving, game);
    };
    CHECK(!driver.has_clear_runway(1500));
    sample(0);
    CHECK(driver.has_clear_runway(500));
    CHECK(!driver.has_clear_runway(1500));
    CHECK(!driver.has_clear_runway(-1));
    sample(1200);
    CHECK(driver.has_clear_runway(1500));
    driver.configure(route());
    CHECK(sample(1010, true) == VMOD_INPUT_UP);
    CHECK(!driver.has_clear_runway(1500));
    game.frame.elapsed_ticks = 100;
    driver.update(api, false, false, game);
    game.frame.elapsed_ticks = 0;
    CHECK(sample(1010, true) == VMOD_INPUT_UP);
    driver.configure(route(true));
    sample(0);
    CHECK(driver.has_clear_runway(1500));
    return 0;
}