#pragma once
// F1 settings drawn as one of NHL 14's own menu screens: the silver header with the "SETTINGS / PAGE" trail,
// the slate panel, the silver bar on the picked row, the legend strip along the bottom. colors sampled from
// the game's Edit Player screen; the lettering is the game's own Helvetica Neue cuts, read from the player's
// disc (cacheboot.big) when the overlay fonts are built, Roboto when the game folder isn't known yet

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct ImFont;
struct ImFontAtlas;

namespace rex::ui {
class ImGuiDialog;
class ImGuiDrawer;
}  // namespace rex::ui

namespace bardown::f1 {

struct Face {
  ImFont* font = nullptr;
  float px = 0;
};

struct Fonts {
  Face crumb, crumb_bold, page, page_on, row, help, legend, key, brand;
  float scale = 1;  // overlay units per 2560x1440 layout unit when the fonts were baked
  bool from_game = false;
  std::vector<std::vector<uint8_t>> bytes;  // the atlas reads them in place
  bool Ready() const;
};

// builds the menu's fonts into the atlas at the sizes the panel uses (the atlas is uploaded once, so every size
// is baked up front). height = the overlay's height in its own units (ImGui's DisplaySize), density = screen
// pixels per unit. fallback = the overlay's own TTF
void LoadFonts(Fonts& fonts, ImFontAtlas* atlas, const std::filesystem::path& game_dir, float height, float density,
               const unsigned char* fallback, size_t fallback_size);

struct Hooks {
  // called from inside the menu's own draw with the menu itself; the caller defers it
  std::function<void(const rex::ui::ImGuiDialog*)> close;
  std::filesystem::path config;  // where each change is saved as it's made
  // bardown's own default for a setting, empty where it has none (the runtime's stands)
  std::function<std::string(const std::string&)> fallback;
};

// settings_classic: F1 opens the runtime's full list instead
bool Classic();

// the pad's own button for the menu: Guide, the PS touchpad or Share. the runtime never hands those to the game,
// so opening the menu can't also press something in it. toggle runs on the thread that pumps SDL events
void WatchPadButton(std::function<void()> toggle);

// held while settings are added to the runtime's list (the tweak thread) and while the menu reads it: the list
// moves when it grows, and what it hands out points into it
std::mutex& RegistryLock();

// F1 or Guide with the menu open: closes it the way B does. nothing while a key is being bound
void Dismiss(rex::ui::ImGuiDialog* menu);

// the menu is waiting for the key to bind: the runtime's own keys (F3, F8, backtick...) shouldn't fire
bool BindingKey(const rex::ui::ImGuiDialog* menu);

std::unique_ptr<rex::ui::ImGuiDialog> Create(rex::ui::ImGuiDrawer* drawer, const Fonts& fonts, Hooks hooks);

}  // namespace bardown::f1
