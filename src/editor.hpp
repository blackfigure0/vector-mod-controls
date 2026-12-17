#pragma once

#include "settings.hpp"

#include <vmod/localization.hpp>

#include <optional>
#include <string>

namespace controls {

enum class Edit {
    enabled = 1, background, defaults, cancel_capture, bind, closed, display_page, main_page, back,
    spectator, clear_binding
};
enum class Notice { idle, capture, save_failed, conflict, reset_conflict };

struct EditCommand {
    Edit kind;
    BindingTarget target{Action::up};
};

class Editor final {
public:
    Editor(const vmod_api& api, const vmod::Localization& localization) noexcept
        : api_(api), localization_(localization) {}
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;

    void open() noexcept;
    void show_display_page(bool value) noexcept;
    void show_spectator(Action action) noexcept;
    void close_spectator() noexcept;
    [[nodiscard]] bool display_page() const noexcept { return display_page_; }
    [[nodiscard]] bool spectator_page() const noexcept { return spectator_.has_value(); }
    void close() noexcept;
    [[nodiscard]] std::string title() const;
    [[nodiscard]] bool visible() const noexcept { return visible_; }
    std::optional<EditCommand> poll() noexcept;
    bool show(const Preferences& preferences, std::optional<BindingTarget> capture, Notice notice,
              std::optional<BindingConflict> conflict = std::nullopt);
    void restore_defaults(Preferences& preferences) const noexcept;

private:
    static void VMOD_CALL on_action(void* context, uint32_t action, vmod_string text) noexcept;
    void choose(uint32_t action) noexcept;
    [[nodiscard]] vmod::Translator translator() const;

    const vmod_api& api_;
    const vmod::Localization& localization_;
    bool visible_ = false;
    bool display_page_ = false;
    std::optional<Action> spectator_;
    std::optional<EditCommand> command_;
};

}