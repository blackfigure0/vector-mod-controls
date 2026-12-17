#include "bindings.hpp"
#include "router.hpp"

#include <cstdlib>
#include <iostream>
#include <string_view>

using namespace controls;
using namespace std::chrono_literals;

#define CHECK(value) do { if (!(value)) { \
    std::cerr << __LINE__ << ": " << #value << '\n'; std::exit(EXIT_FAILURE); \
} } while (false)

void bindings_and_capture() {
    CHECK(defaults == (Bindings{{key('W'), key('A'), key('S'), key('D'), key('Q'), key('E')}}));
    CHECK(parse_binding("255") == key(255));
    CHECK(!parse_binding("0"));
    CHECK(!parse_binding("256"));
    CHECK(!parse_binding("true"));
    CHECK(!parse_binding("23 "));
    CHECK(!parse_binding("xbox:4:A"));
    CHECK(!parse_binding("xbox:0:a"));
    CHECK(!parse_binding("xbox:00:A"));
    for (const auto button : xbox_buttons) {
        for (uint8_t slot = 0; slot < controller_count; ++slot) {
            const auto binding = xbox(slot, button.mask);
            const auto stored = "xbox:" + std::to_string(slot) + ':' + std::string(button.name);
            CHECK(format_binding(binding) == stored);
            CHECK(parse_binding(stored) == binding);
            CHECK(controller_button_name(binding) == button.name);
        }
    }
    CHECK(controller_button_name(key('W')).empty());
    CHECK(controller_button_name(xbox(0, 0)).empty());
    CHECK(controller_button_name(xbox(4, xbox_buttons[0].mask)).empty());

    Snapshot state{};
    state.keys.set('W');
    state.controllers[0] = xbox_buttons[0].mask;
    Capture capture;
    capture.begin({Action::up});
    CHECK(!capture.update(state, true));
    state.keys.set('B');
    CHECK(!capture.update(state, false));
    CHECK(!capture.update(state, true));
    state.keys.set('C');
    state.controllers[1] = xbox_buttons[1].mask;
    const auto captured = capture.update(state, true);
    CHECK(captured && captured->first == BindingTarget{Action::up} && captured->second == xbox(1, xbox_buttons[1].mask));
    CHECK(!capture.active());
    capture.begin({Action::spectator_left, BindingSlot::alternate});
    CHECK(!capture.update(state, true));
    state.keys.set(1);
    CHECK(!capture.update(state, true));
    state.keys.set(8);
    const auto alternate = capture.update(state, true);
    CHECK(alternate && alternate->second == key(8));
    CHECK((alternate->first == BindingTarget{Action::spectator_left, BindingSlot::alternate}));
}

void focus_release_and_background() {
    Router router;
    Snapshot input{};
    router.update(defaults, input, false, 0ms);
    input.keys.set('W');
    CHECK(router.update(defaults, input, true, 15ms) == bit(Action::up));
    CHECK(router.update(defaults, input, false, 30ms) == 0);
    CHECK(router.update(defaults, input, true, 45ms) == 0);
    input.keys.reset();
    CHECK(router.update(defaults, input, true, 60ms) == 0);
    input.keys.set('W');
    CHECK(router.update(defaults, input, true, 75ms) == bit(Action::up));

    Router other;
    auto other_bindings = defaults;
    other_bindings[0] = key('O');
    CHECK(other.update(other_bindings, input, true, 75ms) == 0);
    input.keys.set('O');
    CHECK(other.update(other_bindings, input, true, 90ms) == bit(Action::up));
    router.rearm();
    CHECK(router.update(defaults, input, true, 105ms) == 0);
}

void shared_e_routes_contextual_actions_without_consuming_shift() {
    Router router;
    Snapshot input{};
    input.keys.set('E');
    CHECK(router.update(defaults, input, true, 0ms) == 0);
    input.keys.reset('E');
    CHECK(router.update(defaults, input, true, 1ms) == 0);
    input.keys.set('E');
    CHECK(router.update(defaults, input, true, 10ms) == bit(Action::crouch));
    CHECK(router.update(defaults, input, true, 1000ms) == bit(Action::crouch));
    input.keys.reset('E');
    input.keys.set(left_shift_key);
    CHECK(router.update(defaults, input, true, 1001ms) == 0);
}

void ability_signal_and_controller_disconnect() {
    Router router;
    auto bindings = defaults;
    bindings[static_cast<size_t>(Action::crouch)] = key(left_shift_key);
    bindings[static_cast<size_t>(Action::shoot)] = xbox(3, xbox_buttons[0].mask);
    Snapshot input{};
    router.update(bindings, input, true, 0ms);
    input.controllers[3] = xbox_buttons[0].mask;
    CHECK(router.update(bindings, input, true, 15ms) == bit(Action::shoot));
    input.controllers[3] = 0;
    CHECK(router.update(bindings, input, true, 16ms) == bit(Action::shoot));
    CHECK(router.update(bindings, input, true, 94ms) == bit(Action::shoot));
    CHECK(router.update(bindings, input, true, 95ms) == 0);
    input.keys.set(left_shift_key);
    CHECK(router.update(bindings, input, true, 96ms) == bit(Action::crouch));
    CHECK(router.update(bindings, input, true, 400ms) == bit(Action::crouch));
    input.keys.reset();
    CHECK(router.update(bindings, input, true, 401ms) == 0);
    input.controllers[3] = xbox_buttons[0].mask;
    CHECK(router.update(bindings, input, true, 405ms) == bit(Action::shoot));
    CHECK(router.update(bindings, input, false, 406ms) == 0);
    CHECK(router.update(bindings, input, true, 407ms) == 0);
}

void modifier_capture_and_conflicts_use_the_same_aliases() {
    constexpr std::array aliases{
        std::array<uint8_t, 3>{0x10, 0xa0, 0xa1},
        std::array<uint8_t, 3>{0x11, 0xa2, 0xa3},
        std::array<uint8_t, 3>{0x12, 0xa4, 0xa5}
    };
    for (const auto& group : aliases) {
        const auto combined = group[0];
        for (const auto side : {group[1], group[2]}) {
            CHECK(bindings_overlap(key(combined), key(side)));
            CHECK(bindings_overlap(key(side), key(combined)));
            Capture capture;
            Snapshot input{};
            capture.begin({Action::up});
            CHECK(!capture.update(input, true));
            input.keys.set(combined);
            input.keys.set(side);
            const auto captured = capture.update(input, true);
            CHECK(captured && captured->second == key(side));
            CHECK(!bindings_overlap(key(side), xbox(0, side)));
        }
        CHECK(!bindings_overlap(key(group[1]), key(group[2])));
        for (const auto& other : aliases) {
            if (other[0] == combined) continue;
            CHECK(!bindings_overlap(key(combined), key(other[1])));
            CHECK(!bindings_overlap(key(combined), key(other[2])));
        }
    }
}

int main(int argc, char* argv[]) {
    if (argc == 2 && std::string_view(argv[1]) == "--show-defaults") {
        for (const auto& action : action_definitions) {
            std::cout << action.setting << '=' << (action.routing == Routing::display ? "default" : format_binding(action.primary)) << '\n';
            if (!action.alternate_setting.empty()) std::cout << action.alternate_setting << "=default\n";
        }
        return EXIT_SUCCESS;
    }
    bindings_and_capture();
    modifier_capture_and_conflicts_use_the_same_aliases();
    focus_release_and_background();
    ability_signal_and_controller_disconnect();
    shared_e_routes_contextual_actions_without_consuming_shift();
}