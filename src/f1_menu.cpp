#include "f1_menu.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <string>
#include <utility>

#include <imgui.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/string/numeric.h>
#include <rex/ui/imgui_dialog.h>
#include <toml++/toml.hpp>

#include "big_file.h"

REXCVAR_DEFINE_BOOL(settings_classic, false, "UI", "F1 opens the full settings list instead of the game-styled menu");

namespace bardown::f1 {
namespace {

std::atomic<bool> classic_once{false};

// sampled from the game's Edit Player screen (logs/live/mods-test/proof-modded.png)
constexpr ImU32 Rgb(uint32_t rgb, uint8_t a = 255) {
  return IM_COL32(rgb >> 16 & 0xFF, rgb >> 8 & 0xFF, rgb & 0xFF, a);
}
constexpr ImU32 kHeader[] = {Rgb(0xFFFFFF), Rgb(0xDCE3EC), Rgb(0xB3BDCA)};
constexpr ImU32 kPanel[] = {Rgb(0x424E57), Rgb(0x2B373F), Rgb(0x1F2A31), Rgb(0x0A1118)};
constexpr ImU32 kPicked[] = {Rgb(0xF1F8FC), Rgb(0xE4ECF4), Rgb(0xC2CDD7)};
constexpr ImU32 kLegend[] = {Rgb(0x5A6879), Rgb(0x485567), Rgb(0x1D2634)};
constexpr ImU32 kBrandBar[] = {Rgb(0x0A1018), Rgb(0x02060D)};
constexpr ImU32 kCrumb = Rgb(0x7B8796), kCrumbBold = Rgb(0x3E597B);
constexpr ImU32 kText = Rgb(0xE6E6E6), kTextPicked = Rgb(0x1A252E), kOff = Rgb(0x70757A);
constexpr ImU32 kHelp = Rgb(0x9AA6B4), kRule = Rgb(0x3B4D5B), kEdge = Rgb(0xDCE3EC);
constexpr ImU32 kKey = Rgb(0xE9EEF4), kLegendText = Rgb(0xE4E4E4), kBrand = Rgb(0xC9D2DE);

struct Choice {
  const char* value = "";
  const char* shown = "";
};

struct Row {
  Row(const char* cvar_, const char* label_, const char* help_, std::vector<Choice> choices_)
      : cvar(cvar_), label(label_), help(help_), choices(std::move(choices_)) {}
  const char* cvar = nullptr;  // nullptr: an action
  const char* label = "";
  const char* help = "";
  std::vector<Choice> choices;
  // filled in from the registry when the menu opens
  bool restart = false;
  rex::cvar::FlagType type = rex::cvar::FlagType::String;
  std::string fallback;  // the default
};

struct Page {
  const char* name = "";
  std::vector<Row> rows;
};

const std::vector<Choice> kOnOff = {{"false", "Off"}, {"true", "On"}};

// player-facing pages; the runtime's own categories stay in the full list (Advanced). whether a change needs a
// restart, and which choices exist in this build, come from the settings themselves
std::vector<Page> Pages() {
  return {
      {"Picture",
       {
           {"native_resolution_scale", "Resolution", "How sharp the game draws. The Xbox drew 1280x720.",
            {{"1", "1280x720"}, {"2", "2560x1440"}, {"3", "3840x2160"}}},
           {"native_renderer", "Native renderer",
            "Off, bardown emulates the Xbox's graphics chip instead, which is slower.", kOnOff},
           // only "bilinear" unless the runtime was built with FidelityFX, then the row hides itself
           {"present_effect", "Scaling", "How the picture is stretched to fit your screen.",
            {{"bilinear", "Smooth"}, {"cas", "Sharpened"}, {"fsr", "FSR"}}},
       }},
      {"Display",
       {
           {"vsync_display", "Vsync",
            "Sends frames to the screen in step with your display. Off, they go out as fast as the graphics card "
            "allows.",
            kOnOff},
           {"present_frame_limit", "Frame limit",
            "The most frames a second sent to the screen. The game makes 60, so 60 matches it.",
            {{"off", "Off"}, {"30", "30"}, {"60", "60"}, {"120", "120"}, {"144", "144"}, {"240", "240"}}},
           {"fullscreen", "Fullscreen", "Off puts bardown in a window.", kOnOff},
           {"present_letterbox", "Letterbox",
            "When your screen isn't the game's shape, keeps the picture's shape with black bars. Off stretches it "
            "to fill.",
            kOnOff},
       }},
      {"Advanced",
       {
           {nullptr, "All settings",
            "Every setting bardown and the runtime have, NHL 14's tuning values included, in one long list.",
            {{"", "Open"}}},
       }},
  };
}

// what this build can do: settings it doesn't have, or choices it won't take, drop out
std::vector<Page> Available() {
  std::vector<Page> pages;
  for (Page& page : Pages()) {
    std::vector<Row> rows;
    for (Row& row : page.rows) {
      if (row.cvar) {
        const auto* info = rex::cvar::GetFlagInfo(row.cvar);
        if (!info) continue;
        row.restart = info->lifecycle != rex::cvar::Lifecycle::kHotReload;
        row.type = info->type;
        row.fallback = info->default_value;
        if (const auto& allowed = info->constraints.allowed_values; !allowed.empty())
          std::erase_if(row.choices, [&](const Choice& c) {
            return std::find(allowed.begin(), allowed.end(), c.value) == allowed.end();
          });
        if (row.choices.size() < 2) continue;
      }
      rows.push_back(std::move(row));
    }
    if (!rows.empty()) pages.push_back({page.name, std::move(rows)});
  }
  return pages;
}

// writes just the settings the menu changed into the file, the rest of it as it was: saving every setting would
// also pin whatever the program set for itself or was started with, and lose saved NHL 14 tweaks that haven't
// registered yet
void Save(const std::filesystem::path& config, const std::vector<const Row*>& rows) {
  toml::table t;
  std::error_code ec;
  if (std::filesystem::exists(config, ec)) {
    try {
      t = toml::parse_file(config.string());
    } catch (const toml::parse_error& e) {
      REXLOG_WARN("[settings] {} doesn't read as TOML ({}), changes not saved", config.string(), e.what());
      return;
    }
  }
  for (const Row* row : rows) {
    const std::string now = rex::cvar::GetFlagByName(row->cvar);
    switch (row->type) {
      case rex::cvar::FlagType::Boolean:
        t.insert_or_assign(row->cvar, rex::string::from_string<bool>(now, false));
        break;
      case rex::cvar::FlagType::Int32:
      case rex::cvar::FlagType::Int64:
      case rex::cvar::FlagType::Uint32:
      case rex::cvar::FlagType::Uint64:
        t.insert_or_assign(row->cvar, int64_t(std::strtoll(now.c_str(), nullptr, 10)));
        break;
      default:
        t.insert_or_assign(row->cvar, now);
    }
  }
  std::ofstream out(config);
  out << t << "\n";
  if (out)
    REXLOG_INFO("[settings] saved {} change(s) to {}", rows.size(), config.string());
  else
    REXLOG_WARN("[settings] couldn't write {}", config.string());
}

class Menu final : public rex::ui::ImGuiDialog {
 public:
  Menu(rex::ui::ImGuiDrawer* drawer, const Fonts& fonts, Hooks hooks)
      : ImGuiDialog(drawer), f_(fonts), hooks_(std::move(hooks)), pages_(Available()) {
    for (int i = 0; i < int(pages_.size()); ++i)
      if (std::string(pages_[size_t(i)].name) == "Display") page_ = i;
  }
  ~Menu() override {
    if (!changed_.empty()) Save(hooks_.config, changed_);
  }

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  // index into the row's choices of the current value, or -1 when it holds something the page doesn't offer
  static int Current(const Row& row) {
    if (!row.cvar) return 0;
    const std::string now = rex::cvar::GetFlagByName(row.cvar);
    for (int i = 0; i < int(row.choices.size()); ++i) {
      const char* value = row.choices[size_t(i)].value;
      const bool same = row.type == rex::cvar::FlagType::Boolean
                            ? rex::string::from_string<bool>(now, false) == (std::string(value) == "true")
                            : now == value;
      if (same) return i;
    }
    return -1;
  }
  void Set(const Row& row, const std::string& value) {
    if (!rex::cvar::SetFlagByName(row.cvar, value)) return;
    if (std::find(changed_.begin(), changed_.end(), &row) == changed_.end()) changed_.push_back(&row);
  }
  void Step(const Row& row, int dir) {
    if (!row.cvar) {
      hooks_.classic(this);
      return;
    }
    const int n = int(row.choices.size()), cur = Current(row);
    const int next = cur < 0 ? (dir > 0 ? 0 : n - 1) : (cur + dir + n) % n;
    Set(row, row.choices[size_t(next)].value);
  }
  void Reset(const Row& row) {
    if (row.cvar) Set(row, row.fallback);
  }
  void Input(const Page& page);

  // the panel was laid out at 2560x1440: P() turns those numbers into screen units. s_ follows the screen each
  // frame (a window resized, fullscreen toggled from this menu); the fonts stay baked at the size they opened at
  ImVec2 P(float x, float y) const { return {origin_.x + x * s_, origin_.y + y * s_}; }
  float S(float v) const { return v * s_; }
  float Px(const Face& face) const { return face.px * s_ / f_.scale; }
  void Text(const Face& face, float x, float y, ImU32 col, const char* text, float wrap = 0) const {
    dl_->AddText(face.font, Px(face), P(x, y), col, text, nullptr, wrap > 0 ? S(wrap) : 0.0f);
  }
  float Width(const Face& face, const char* text) const {
    return face.font->CalcTextSizeA(Px(face), FLT_MAX, 0.0f, text).x / s_;
  }
  void Gradient(float x0, float y0, float x1, float y1, const ImU32* stops, int n) const;
  float Key(float x, float y, const char* label) const;

  const Fonts& f_;
  Hooks hooks_;
  std::vector<Page> pages_;
  std::vector<const Row*> changed_;  // rows live in pages_, which never changes after construction
  int page_ = 0, pick_ = 0;
  ImDrawList* dl_ = nullptr;
  ImVec2 origin_;
  float s_ = 1;
  bool logged_atlas_ = false;
};

void Menu::Gradient(float x0, float y0, float x1, float y1, const ImU32* stops, int n) const {
  const float band = (y1 - y0) / float(n - 1);
  for (int i = 0; i + 1 < n; ++i) {
    const float a = y0 + band * float(i), b = i + 2 == n ? y1 : a + band;
    dl_->AddRectFilledMultiColor(P(x0, a), P(x1, b), stops[i], stops[i], stops[i + 1], stops[i + 1]);
  }
}

// a light keycap like the game's LB/RB plates; returns where the next thing goes
float Menu::Key(float x, float y, const char* label) const {
  const float w = std::max(Width(f_.key, label) + 26.0f, 44.0f);
  dl_->AddRectFilled(P(x, y), P(x + w, y + 44), kKey, S(8));
  Text(f_.key, x + (w - Width(f_.key, label)) / 2, y + 6, kTextPicked, label);
  return x + w;
}

void Menu::Input(const Page& page) {
  const int rows = int(page.rows.size()), pages = int(pages_.size());
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) hooks_.close(this);
  if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) pick_ = (pick_ + 1) % rows;
  if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) pick_ = (pick_ + rows - 1) % rows;
  if (ImGui::IsKeyPressed(ImGuiKey_E, false) || ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) {
    page_ = (page_ + 1) % pages;
    pick_ = 0;
    return;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Q, false) || ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) {
    page_ = (page_ + pages - 1) % pages;
    pick_ = 0;
    return;
  }
  const Row& row = page.rows[size_t(pick_)];
  if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) Step(row, +1);
  if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) Step(row, -1);
  if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
      ImGui::IsKeyPressed(ImGuiKey_Space, false))
    Step(row, +1);
  if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) Reset(row);
}

void Menu::OnDraw(ImGuiIO& io) {
  if (pages_.empty()) {
    hooks_.close(this);
    return;
  }
  if (!logged_atlas_ && io.Fonts->TexData) {
    REXLOG_INFO("[settings] overlay font atlas {}x{}", io.Fonts->TexData->Width, io.Fonts->TexData->Height);
    logged_atlas_ = true;
  }
  // the runtime keeps input from the game only while an overlay wants it; keys alone never set that
  ImGui::SetNextFrameWantCaptureMouse(true);
  ImGui::SetNextFrameWantCaptureKeyboard(true);

  page_ = std::clamp(page_, 0, int(pages_.size()) - 1);
  const Page& page = pages_[size_t(page_)];
  pick_ = std::clamp(pick_, 0, int(page.rows.size()) - 1);

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::Begin("##nhl_settings", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
  dl_ = ImGui::GetWindowDrawList();
  s_ = io.DisplaySize.y / 1440.0f;
  origin_ = {(io.DisplaySize.x - S(2560)) / 2, 0};
  dl_->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 170));

  Input(page);

  constexpr float L = 560, R = 2000, T = 150, B = 1190;
  // header strip with the trail: "SETTINGS / DISPLAY"
  Gradient(L, T, R, T + 92, kHeader, 3);
  Text(f_.crumb, L + 80, T + 26, kCrumb, "SETTINGS /");
  std::string title = page.name;
  std::transform(title.begin(), title.end(), title.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  Text(f_.crumb_bold, L + 80 + Width(f_.crumb, "SETTINGS / "), T + 20, kCrumbBold, title.c_str());
  Gradient(L, T + 92, R, B, kPanel, 4);
  dl_->AddLine(P(L, B), P(R, B), kEdge, S(4));

  // pages: Q < Picture Display Advanced > E, the open one bright and underlined
  const ImVec2 mouse = io.MousePos;
  const auto hit = [&](float x0, float y0, float x1, float y1) {
    const ImVec2 a = P(x0, y0), b = P(x1, y1);
    return mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y;
  };
  const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  float x = Key(L + 80, T + 140, "Q") + 30;
  for (int i = 0; i < int(pages_.size()); ++i) {
    const bool on = i == page_;
    const Face& face = on ? f_.page_on : f_.page;
    const char* name = pages_[size_t(i)].name;
    const float w = Width(face, name);
    Text(face, x, T + 142, on ? kText : kOff, name);
    if (on) dl_->AddRectFilled(P(x, T + 192), P(x + w, T + 197), kText);
    if (click && hit(x, T + 134, x + w, T + 200)) {
      page_ = i;
      pick_ = 0;
    }
    x += w + 44;
  }
  Key(x - 14, T + 140, "E");

  // the rows: name on the left, < value > on the right, the picked one on the game's silver bar
  const float top0 = T + 260, pitch = 54, vx = R - 230;
  for (int i = 0; i < int(page.rows.size()); ++i) {
    const Row& row = page.rows[size_t(i)];
    const float top = top0 + pitch * float(i);
    if (hit(L + 10, top - 3, R - 60, top + 48) && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || click))
      pick_ = i;
    const bool picked = i == pick_;
    if (picked) Gradient(L + 10, top - 3, R - 60, top + 48, kPicked, 3);
    const ImU32 col = picked ? kTextPicked : kText;
    Text(f_.row, L + 84, top + 2, col, row.label);

    const int cur = Current(row);
    const std::string shown = cur >= 0 ? row.choices[size_t(cur)].shown : rex::cvar::GetFlagByName(row.cvar);
    const float w = Width(f_.row, shown.c_str());
    if (row.cvar) {
      dl_->AddTriangleFilled(P(vx - 60, top + 25), P(vx - 40, top + 12), P(vx - 40, top + 38), col);
      dl_->AddTriangleFilled(P(vx + 110, top + 25), P(vx + 90, top + 12), P(vx + 90, top + 38), col);
    }
    Text(f_.row, vx + (120 - w) / 2 - 30, top + 2, col, shown.c_str());
    if (click && hit(L + 10, top - 3, R - 60, top + 48)) {
      if (row.cvar && hit(vx - 70, top - 3, vx - 25, top + 48))
        Step(row, -1);
      else
        Step(row, +1);
    }
  }

  // what the picked row does, and when a change counts
  const Row& row = page.rows[size_t(pick_)];
  const float hy = top0 + pitch * float(page.rows.size()) + 36;
  dl_->AddLine(P(L + 80, hy), P(R - 80, hy), kRule, S(2));
  std::string help = row.help;
  if (row.cvar) help += row.restart ? " Takes effect the next time bardown starts." : " Takes effect at once.";
  Text(f_.help, L + 80, hy + 22, kHelp, help.c_str(), R - L - 160);

  // legend and the bottom bar, full width like the game's, the legend from the screen's left edge
  const float sw = io.DisplaySize.x / s_, sx = -origin_.x / s_;
  Gradient(sx, 1205, sx + sw, 1278, kLegend, 3);
  float lx = sx + 190;
  for (const auto& [key, label] : {std::pair{"Esc", "Back"}, std::pair{"Enter", "Change"},
                                   std::pair{"Del", "Default"}, std::pair{"Q / E", "Page"}}) {
    lx = Key(lx, 1220, key) + 16;
    Text(f_.legend, lx, 1216, kLegendText, label);
    lx += Width(f_.legend, label) + 70;
  }
  Gradient(sx, 1278, sx + sw, 1355, kBrandBar, 2);
  Text(f_.brand, sx + 190, 1290, kBrand, "bardown");

  ImGui::End();
}

}  // namespace

void LoadFonts(Fonts& fonts, ImFontAtlas* atlas, const std::filesystem::path& game_dir, float height, float density,
               const unsigned char* fallback, size_t fallback_size) {
  fonts.scale = (height > 0 ? height : 1440.0f) / 1440.0f;
  fonts.bytes.clear();
  if (!game_dir.empty()) {
    const char* names[] = {"fe/ion/fonts/eahelveticaneuemed-mod.ttf", "fe/ion/fonts/eahelveticaneueconbol-mod.ttf",
                           "fe/ion/fonts/eahelveticaneuehv-mod.ttf"};
    for (const char* name : names)
      if (auto ttf = big::ReadEntry(game_dir / "cacheboot.big", name); ttf && ttf->size() >= 1024)
        fonts.bytes.push_back(std::move(*ttf));
  }
  fonts.from_game = fonts.bytes.size() == 3;

  const auto add = [&](int face, float px) {
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    cfg.OversampleH = cfg.OversampleV = 2;
    cfg.RasterizerDensity = density;  // baked at screen pixels, laid out in the overlay's units
    const float size = std::round(px * fonts.scale);
    ImFont* font = nullptr;
    if (fonts.from_game) {
      auto& ttf = fonts.bytes[size_t(face)];
      font = atlas->AddFontFromMemoryTTF(ttf.data(), int(ttf.size()), size, &cfg);
      if (!font) {
        REXLOG_WARN("[settings] the game's font {} didn't load, that face uses the overlay font", face);
        fonts.from_game = false;
      }
    }
    if (!font)
      font = atlas->AddFontFromMemoryTTF(const_cast<unsigned char*>(fallback), int(fallback_size), size, &cfg);
    return Face{font, size};
  };
  enum { kMedium, kBold, kHeavy };
  fonts.crumb = add(kMedium, 46);
  fonts.crumb_bold = add(kBold, 56);
  fonts.page = add(kMedium, 40);
  fonts.page_on = add(kBold, 40);
  fonts.row = add(kBold, 40);
  fonts.help = add(kMedium, 36);
  fonts.legend = add(kMedium, 42);
  fonts.key = add(kBold, 30);
  fonts.brand = add(kHeavy, 54);
  if (fonts.from_game)
    REXLOG_INFO("[settings] menu lettering from the game's own fonts");
  else if (fonts.bytes.size() != 3)
    REXLOG_INFO("[settings] the game's fonts aren't readable yet ({}), the menu uses the overlay font",
                game_dir.empty() ? "no game folder" : (game_dir / "cacheboot.big").string());
}

bool Fonts::Ready() const {
  const auto faces = {&crumb, &crumb_bold, &page, &page_on, &row, &help, &legend, &key, &brand};
  return std::all_of(faces.begin(), faces.end(), [](const Face* f) { return f->font != nullptr; });
}

bool Classic() { return classic_once.exchange(false) || REXCVAR_GET(settings_classic); }
void OpenClassicOnce() { classic_once = true; }

std::unique_ptr<rex::ui::ImGuiDialog> Create(rex::ui::ImGuiDrawer* drawer, const Fonts& fonts, Hooks hooks) {
  return std::make_unique<Menu>(drawer, fonts, std::move(hooks));
}

}  // namespace bardown::f1
