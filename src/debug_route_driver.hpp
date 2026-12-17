#pragma once

#include <vmod/debug_session.hpp>
#include <vmod/sdk.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>
#include <string_view>
#include <vector>

namespace controls {

class RouteDriver final {
public:
    void configure(const nlohmann::json& arguments) {
        auto level = arguments.at("level").get<std::string>();
        const auto& entries = arguments.at("regions");
        const auto trace = arguments.at("trace").get<bool>();
        if (!level.ends_with(".xml") || level.size() >= 64 || !entries.is_array()
            || entries.empty() || entries.size() > 512) throw std::runtime_error("Invalid route");
        std::vector<Region> regions;
        std::vector<std::string> prerequisites;
        for (const auto& entry : entries) {
            Region region{entry.at("id").get<std::string>(), entry.at("key").get<uint32_t>(),
                          entry.at("rect").at(0).get<double>(), entry.at("rect").at(1).get<double>(),
                          entry.at("rect").at(2).get<double>(), entry.at("rect").at(3).get<double>(),
                          entry.at("omit").get<bool>(), std::nullopt};
            constexpr auto directions = VMOD_INPUT_UP | VMOD_INPUT_LEFT | VMOD_INPUT_DOWN | VMOD_INPUT_RIGHT;
            if (region.id.empty() || region.id.size() > 16 || !std::has_single_bit(region.key)
                || (region.key & ~directions) || !std::isfinite(region.x) || !std::isfinite(region.y)
                || !std::isfinite(region.width) || !std::isfinite(region.height)
                || region.width <= 0 || region.height <= 0
                || std::ranges::any_of(regions, [&](const Region& other) { return other.id == region.id; }))
                throw std::runtime_error("Invalid route region");
            regions.push_back(std::move(region));
            prerequisites.push_back(entry.value("after", std::string{}));
        }
        for (size_t index = 0; index < regions.size(); ++index) {
            const auto& predecessor = prerequisites[index];
            if (predecessor.empty()) continue;
            const auto region = std::ranges::find(regions, predecessor, &Region::id);
            if (region == regions.end() || region->id == regions[index].id)
                throw std::runtime_error("Invalid preceding route region");
            regions[index].after = static_cast<size_t>(region - regions.begin());
        }
        level_ = std::move(level);
        regions_ = std::move(regions);
        trace_ = trace;
        reset();
    }

    void clear() noexcept {
        regions_.clear();
        reset();
    }

    bool configured() const noexcept { return !regions_.empty(); }

    bool has_clear_runway(double distance) const noexcept {
        if (!previous_ || pressed_ || !(distance > 0) || !std::isfinite(distance)) return false;
        return std::ranges::none_of(regions_, [&](const Region& region) {
            return !region.used && !region.omit && region.x + region.width >= previous_->x
                && region.x <= previous_->x + distance;
        });
    }

    uint32_t update(const vmod_api& api, bool playing, bool driving, auto& endpoint) {
        if (!driving) pressed_ = 0;
        if (!api.get_scene_frame || !api.get_scene_actor) return 0;
        vmod_scene_frame frame{};
        if (api.get_scene_frame(api.context, &frame) != VMOD_OK) return release();
        if (generation_ != frame.generation || frame.elapsed_ticks < last_tick_) {
            reset();
            generation_ = frame.generation;
        }
        last_tick_ = frame.elapsed_ticks;
        if (std::string_view(frame.level, strnlen(frame.level, sizeof(frame.level))) != level_) return release();
        if (frame.state != state_) {
            state_ = frame.state;
            endpoint.emit("state", {{"route_scene", state_}, {"level", level_}, {"tick", frame.elapsed_ticks},
                                     {"generation", frame.generation}, {"active", true}, {"actions", pressed_},
                                     {"playing", playing}});
        }
        if (!playing || frame.state != VMOD_SCENE_PLAYING || !frame.elapsed_ticks) return release();
        vmod_scene_actor actor{};
        if (api.get_scene_actor(api.context, &actor) != VMOD_OK) return release();
        const auto* contact = actor.contact_count && actor.contact_count <= VMOD_CONTACT_CAPACITY
            ? &actor.contacts[actor.contact_count - 1] : nullptr;
        const Sample sample{contact ? contact->x : frame.anchor[0], contact ? contact->y : frame.anchor[1],
                            frame.elapsed_ticks};
        const auto animation = std::string_view(frame.animation, strnlen(frame.animation, sizeof(frame.animation)));
        if (trace_ && sample.tick >= trace_after_) {
            trace_after_ = sample.tick + 10;
            endpoint.emit("state", {{"route_pose", true}, {"tick", sample.tick}, {"x", sample.x}, {"y", sample.y},
                                     {"contact", contact != nullptr}, {"animation", animation},
                                     {"motion_frame", actor.motion_frame}, {"flags", actor.flags},
                                     {"direction", actor.direction}, {"anchor", {frame.anchor[0], frame.anchor[1]}},
                                     {"active", true}, {"actions", pressed_}, {"playing", playing}});
        }
        if (!std::isfinite(sample.x) || !std::isfinite(sample.y) || (actor.flags & VMOD_CONTACT_CUTSCENE))
            return release();
        if (previous_ && previous_->tick == sample.tick) return pressed_;
        auto start = previous_.value_or(sample);
        if (sample.tick - start.tick > 4 || std::hypot(sample.x - start.x, sample.y - start.y) > 600)
            start = sample;
        previous_ = sample;
        if (!driving) {
            for (auto& region : regions_) {
                if (!region.used && region.entry(start, sample) && !region.entry(sample, sample)) {
                    region.used = true;
                }
            }
            return 0;
        }
        if (pressed_) {
            if (sample.tick <= held_through_) return pressed_;
            pressed_ = 0;
            return 0;
        }
        Region* selected = nullptr;
        double first = 2.;
        for (auto& region : regions_) {
            if (region.used || (region.after && !regions_[*region.after].used)) continue;
            const auto entry = region.entry(start, sample);
            if (entry && *entry < first) {
                first = *entry;
                selected = &region;
            }
        }
        if (!selected) return 0;
        selected->used = true;
        endpoint.emit("input", {{"route_key", selected->id}, {"key", selected->key}, {"omitted", selected->omit},
                                {"tick", sample.tick}, {"x", sample.x}, {"y", sample.y}, {"playing", playing},
                                {"actions", selected->omit ? 0 : selected->key},
                                {"animation", animation}, {"motion_frame", actor.motion_frame}});
        if (selected->omit) return 0;
        pressed_ = selected->key;
        held_through_ = sample.tick + 2;
        return pressed_;
    }

private:
    struct Sample {
        double x;
        double y;
        uint32_t tick;
    };

    struct Region {
        std::string id;
        uint32_t key;
        double x, y, width, height;
        bool omit;
        std::optional<size_t> after;
        bool used{};

        std::optional<double> entry(const Sample& previous, const Sample& current) const noexcept {
            double first = 0., last = 1.;
            if (!clip(previous.x, current.x, x, width, first, last)
                || !clip(previous.y, current.y, y, height, first, last)) return std::nullopt;
            return first;
        }

        static bool clip(double start, double end, double low, double width,
                         double& first, double& last) noexcept {
            const auto distance = end - start;
            if (distance == 0.) return start >= low && start <= low + width;
            const auto lower = (low - start) / distance;
            const auto upper = (low + width - start) / distance;
            first = std::max(first, std::min(lower, upper));
            last = std::min(last, std::max(lower, upper));
            return first <= last;
        }
    };

    uint32_t release() noexcept {
        previous_.reset();
        pressed_ = 0;
        return 0;
    }

    void reset() noexcept {
        release();
        last_tick_ = 0;
        state_ = 0;
        trace_after_ = 0;
        for (auto& region : regions_) region.used = false;
    }

    std::string level_;
    std::vector<Region> regions_;
    std::optional<Sample> previous_;
    uint64_t generation_{};
    uint32_t state_{}, pressed_{}, held_through_{}, trace_after_{}, last_tick_{};
    bool trace_{};
};

}