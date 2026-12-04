#pragma once
// F1 settings drawn as one of NHL 14's own menu screens: the silver header with the "SETTINGS / PAGE" trail,
// the slate panel, the silver bar on the picked row, the legend strip along the bottom. colors sampled from
// the game's Edit Player screen; the lettering is the game's own Helvetica Neue cuts, read from the player's
// disc (cacheboot.big) when the overlay fonts are built, Roboto when the game folder isn't known yet

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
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
  // both are called from inside the menu's own draw with the menu itself; the caller defers them
  std::function<void(const rex::ui::ImGuiDialog*)> close;    // Esc
  std::function<void(const rex::ui::ImGuiDialog*)> classic;  // swap to the full settings list
  std::filesystem::path config;   // where changes are saved when the menu closes
};

// settings_classic: F1 opens the runtime's full list instead
bool Classic();
// the next Classic() answers true once (the menu's "All settings" row)
void OpenClassicOnce();

std::unique_ptr<rex::ui::ImGuiDialog> Create(rex::ui::ImGuiDrawer* drawer, const Fonts& fonts, Hooks hooks);

}  // namespace bardown::f1
