#pragma once

#include "bindings.hpp"

#include <chrono>

namespace controls {

class Router final {
public:

    uint8_t update(const Bindings& bindings, const Snapshot& input, bool usable,
                   std::chrono::milliseconds now) noexcept;
    void rearm() noexcept;

private:
    uint8_t held_ = 0;
    uint8_t blocked_ = routing_mask(Routing::held) | routing_mask(Routing::pulse);
    uint8_t abilities_ = 0;
    std::array<std::chrono::milliseconds, gameplay_count> until_{};
};

}