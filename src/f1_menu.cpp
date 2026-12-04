#include "f1_menu.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/string/numeric.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/imgui_keys.h>
#include <rex/ui/keybinds.h>
#include <toml++/toml.hpp>

#include "big_file.h"

REXCVAR_DEFINE_BOOL(settings_classic, false, "UI", "F1 opens the full settings list instead of the game-styled menu");

namespace bardown::f1 {
namespace {

std::atomic<bool> opened_by_pad{false};
std::mutex registry_lock;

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
// the 360's face buttons, as the game's legend draws them
constexpr ImU32 kPadA = Rgb(0x5E9A1A), kPadB = Rgb(0xC8281E), kPadY = Rgb(0xD9A400);

constexpr std::string_view kTweaks = "NHL 14/";
constexpr double kCloseTime = 0.15;
constexpr std::string_view kKeybinds = "Input/Keybinds";

bool StartsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return s;
}
std::string Upper(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  return s;
}
std::string Number(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.6g", v);
  return b;
}

struct Choice {
  std::string value, shown;
};

enum class Kind {
  kChoices,  // < value > through a fixed list
  kNumber,   // < value > in steps, or typed
  kText,     // typed
  kKey,      // the next key pressed
  kGroup,    // opens a list of its own
  kNote,     // a line of text, nothing to change
};

struct Member {
  std::vector<std::string> path;  // "AI/Analysis/Dumping" -> AI, Analysis, Dumping
  std::string name;
};

std::vector<std::string> Split(std::string_view category) {
  std::vector<std::string> path;
  for (size_t at = 0; at <= category.size();) {
    size_t end = category.find('/', at);
    if (end == std::string_view::npos) end = category.size();
    if (end > at) path.emplace_back(category.substr(at, end - at));
    at = end + 1;
  }
  return path;
}

struct Row {
  Kind kind = Kind::kNote;
  std::string cvar, label, help;
  std::vector<Choice> choices;
  bool restart = false;
  rex::cvar::FlagType type = rex::cvar::FlagType::String;
  std::string fallback;
  std::optional<double> lo, hi;
  double step = 1;
  bool combos = false;  // a key for the pad: Shift, Ctrl or Alt held with it counts
  // a group: its settings, each with the folders it sits in below the group's own
  std::vector<Member> members;
  size_t depth = 0;
  std::string what;  // whose settings these are, for the help line of the folders inside
};

// a hand-picked row: player words over a setting
struct Pick {
  const char* cvar = "";
  const char* label = "";
  const char* help = "";
  std::vector<Choice> choices;  // empty: what the setting's type says
};

const std::vector<Choice> kOnOff = {{"false", "Off"}, {"true", "On"}};

struct PageSpec {
  const char* name = "";
  std::vector<Pick> picks;
};

// player-facing pages; whether a change needs a restart, and which choices exist in this build, come from the
// settings themselves
const std::vector<PageSpec>& Specs() {
  static const std::vector<PageSpec> specs = {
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
      {"Sound",
       {
           {"audio_mute", "Mute", "Silences the game. It keeps running as before.", kOnOff},
       }},
      {"Controls",
       {
           {"mnk_mode", "Keyboard play",
            "Plays with the keyboard as a pad: each pad button on a key of its own, set under Keys for the pad.",
            kOnOff},
           {"mnk_mouse", "Mouse as right stick", "With keyboard play on, the mouse moves the right stick.", kOnOff},
           {"mnk_sensitivity", "Mouse speed", "How far the right stick moves for a move of the mouse.", {}},
       }},
  };
  return specs;
}

const rex::cvar::FlagEntry* Info(const std::string& name) {
  const auto* info = rex::cvar::GetFlagInfo(name);
  return info && info->type != rex::cvar::FlagType::Command && !info->is_debug_only ? info : nullptr;
}

// a row for a setting, worded from the registry; nullopt for what the menu can't show
std::optional<Row> FromRegistry(const std::string& name, const Pick* pick = nullptr) {
  const auto* info = Info(name);
  if (!info) return std::nullopt;
  Row row;
  row.cvar = name;
  row.restart = info->lifecycle != rex::cvar::Lifecycle::kHotReload;
  row.type = info->type;
  row.fallback = info->default_value;
  row.lo = info->constraints.min;
  row.hi = info->constraints.max;
  const bool tweak = StartsWith(info->category, kTweaks);
  row.label = pick ? pick->label : tweak && StartsWith(name, "nhl_") ? name.substr(4) : name;
  if (pick)
    row.help = pick->help;
  else if (tweak)
    row.help = "One of the game's own tuning values.";
  else
    row.help = info->description;
  if (StartsWith(info->category, kKeybinds) && !pick && !info->description.empty()) {
    row.label = info->description;
    row.help = "Press Enter, then the key for it. The old key goes.";
  }

  using T = rex::cvar::FlagType;
  if (pick && !pick->choices.empty()) {
    row.kind = Kind::kChoices;
    row.choices = pick->choices;
  } else if (info->type == T::Boolean) {
    row.kind = Kind::kChoices;
    row.choices = kOnOff;
  } else if (!info->constraints.allowed_values.empty()) {
    row.kind = Kind::kChoices;
    for (const auto& v : info->constraints.allowed_values) row.choices.push_back({v, v});
  } else if (info->type == T::String) {
    row.kind = StartsWith(info->category, kKeybinds) ? Kind::kKey : Kind::kText;
    row.combos = info->category == "Input/Keybinds/Controller";
  } else {
    row.kind = Kind::kNumber;
    if (info->type == T::Double) {
      // a twentieth of the range, or a tenth of the value's own size
      if (row.lo && row.hi && *row.lo < *row.hi) {
        row.step = (*row.hi - *row.lo) / 20;
      } else {
        double size = std::fabs(std::strtod(row.fallback.c_str(), nullptr));
        if (size == 0) size = std::fabs(std::strtod(rex::cvar::GetFlagByName(name).c_str(), nullptr));
        row.step = size > 0 ? std::pow(10.0, std::floor(std::log10(size)) - 1) : 0.1;
      }
    }
  }
  if (row.kind == Kind::kChoices) {
    if (const auto& allowed = info->constraints.allowed_values; !allowed.empty())
      std::erase_if(row.choices, [&](const Choice& c) {
        return std::find(allowed.begin(), allowed.end(), c.value) == allowed.end();
      });
    if (row.choices.size() < 2) return std::nullopt;
  }
  return row;
}

Row Group(std::string label, std::string help, std::vector<Member> members, size_t depth, std::string what) {
  Row row;
  row.kind = Kind::kGroup;
  row.label = std::move(label);
  row.help = std::move(help);
  row.members = std::move(members);
  row.depth = depth;
  row.what = std::move(what);
  return row;
}

// one level of a group's tree: its folders first, then the settings that sit at this level
std::vector<Row> Folder(const std::vector<Member>& members, size_t depth, const std::string& what) {
  std::map<std::string, std::vector<Member>> folders;
  std::vector<Row> rows, here;
  for (const Member& m : members) {
    if (m.path.size() > depth)
      folders[m.path[depth]].push_back(m);
    else if (auto row = FromRegistry(m.name))
      here.push_back(std::move(*row));
  }
  for (auto& [name, inside] : folders)
    rows.push_back(Group(name, what + " under " + name + ".", std::move(inside), depth + 1, what));
  std::move(here.begin(), here.end(), std::back_inserter(rows));
  return rows;
}

Row Note(std::string label, std::string help) {
  Row row;
  row.label = std::move(label);
  row.help = std::move(help);
  return row;
}

struct Page {
  std::string name;
  std::vector<Row> rows;
  std::vector<std::string> pool;  // what the search looks through; empty: no search on this page
};

// every page as this build and this moment have it: the game's tuning values only exist once it has booted
std::vector<Page> BuildPages() {
  std::set<std::string> picked;
  std::vector<Page> pages;
  for (const PageSpec& spec : Specs()) {
    Page page{spec.name, {}, {}};
    for (const Pick& pick : spec.picks)
      if (auto row = FromRegistry(pick.cvar, &pick)) {
        picked.insert(pick.cvar);
        page.rows.push_back(std::move(*row));
      }
    pages.push_back(std::move(page));
  }

  // the rest by category: the tuning values on their own page, key binds on Controls, everything else Advanced
  std::vector<Member> tweaks, other;
  std::map<std::string, std::vector<Member>> keys;
  for (const std::string& name : rex::cvar::ListFlags()) {
    const auto* info = Info(name);
    if (!info || picked.count(name)) continue;
    const std::string& cat = info->category;
    if (StartsWith(cat, kTweaks))
      tweaks.push_back({Split(cat.substr(kTweaks.size())), name});
    else if (StartsWith(cat, kKeybinds))
      keys[cat].push_back({{}, name});
    else if (name != "settings_classic" && FromRegistry(name))
      other.push_back({Split(cat.empty() ? "Other" : cat), name});
  }

  auto& controls = *std::find_if(pages.begin(), pages.end(), [](const Page& p) { return p.name == "Controls"; });
  if (auto it = keys.find("Input/Keybinds/Controller"); it != keys.end())
    controls.rows.push_back(Group("Keys for the pad", "Which key presses which pad button in keyboard play.",
                                  it->second, 0, {}));
  if (auto it = keys.find("Input/Keybinds/System"); it != keys.end())
    controls.rows.push_back(Group("Keys for bardown", "The keys for this menu, the console and the other overlays.",
                                  it->second, 0, {}));

  Page nhl{"NHL 14", {}, {}};
  for (const Member& m : tweaks) nhl.pool.push_back(m.name);
  nhl.rows = Folder(tweaks, 0, "The game's own tuning values");
  if (nhl.rows.empty())
    nhl.rows.push_back(Note("Still starting", "The game's own tuning values show up here once it has finished "
                                              "starting. Close the menu and open it again in a moment."));
  pages.push_back(std::move(nhl));

  Page advanced{"Advanced", {}, {}};
  for (const Member& m : other) advanced.pool.push_back(m.name);
  advanced.rows = Folder(other, 0, "The runtime's own settings");
  pages.push_back(std::move(advanced));

  std::erase_if(pages, [](const Page& p) { return p.rows.empty(); });
  return pages;
}

// writes just the settings the menu changed into the file, the rest of it as it was: saving every setting would
// also pin whatever the program set for itself or was started with, and lose saved NHL 14 tweaks that haven't
// registered yet
void Save(const std::filesystem::path& config, const std::map<std::string, bool>& changes) {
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
  for (const auto& [name, back_to_default] : changes) {
    if (back_to_default) {
      t.erase(name);
      continue;
    }
    const auto* info = rex::cvar::GetFlagInfo(name);
    if (!info) continue;
    const std::string now = rex::cvar::GetFlagByName(name);
    switch (info->type) {
      case rex::cvar::FlagType::Boolean:
        t.insert_or_assign(name, rex::string::from_string<bool>(now, false));
        break;
      case rex::cvar::FlagType::Int32:
      case rex::cvar::FlagType::Int64:
      case rex::cvar::FlagType::Uint32:
      case rex::cvar::FlagType::Uint64:
        t.insert_or_assign(name, int64_t(std::strtoll(now.c_str(), nullptr, 10)));
        break;
      case rex::cvar::FlagType::Double:
        t.insert_or_assign(name, std::strtod(now.c_str(), nullptr));
        break;
      default:
        t.insert_or_assign(name, now);
    }
  }
  std::ofstream out(config);
  out << t << "\n";
  if (!out) REXLOG_WARN("[settings] couldn't write {}", config.string());
}

// what the menu reads off the pads: every connected pad counts, like the game's own menus
enum PadBit : uint32_t {
  kUp = 1 << 0,
  kDown = 1 << 1,
  kLeft = 1 << 2,
  kRight = 1 << 3,
  kA = 1 << 4,
  kB = 1 << 5,
  kY = 1 << 6,
  kLB = 1 << 7,
  kRB = 1 << 8,
};

uint32_t ReadPads() {
  int n = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&n);
  if (!ids) return 0;
  uint32_t held = 0;
  constexpr std::pair<SDL_GamepadButton, uint32_t> kButtons[] = {
      {SDL_GAMEPAD_BUTTON_DPAD_UP, kUp},       {SDL_GAMEPAD_BUTTON_DPAD_DOWN, kDown},
      {SDL_GAMEPAD_BUTTON_DPAD_LEFT, kLeft},   {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, kRight},
      {SDL_GAMEPAD_BUTTON_SOUTH, kA},          {SDL_GAMEPAD_BUTTON_EAST, kB},
      {SDL_GAMEPAD_BUTTON_NORTH, kY},          {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, kLB},
      {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, kRB},
  };
  for (int i = 0; i < n; ++i) {
    // the runtime's input driver has every pad open; the menu reads the same handles
    SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i]);
    if (!pad) continue;
    for (const auto& [button, bit] : kButtons)
      if (SDL_GetGamepadButton(pad, button)) held |= bit;
    // the left stick past half way counts as the d-pad
    constexpr int kHalf = 16384;
    const int x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX), y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    if (y < -kHalf) held |= kUp;
    if (y > kHalf) held |= kDown;
    if (x < -kHalf) held |= kLeft;
    if (x > kHalf) held |= kRight;
  }
  SDL_free(ids);
  return held;
}

class Menu final : public rex::ui::ImGuiDialog {
 public:
  Menu(rex::ui::ImGuiDrawer* drawer, const Fonts& fonts, Hooks hooks)
      : ImGuiDialog(drawer), f_(fonts), hooks_(std::move(hooks)) {
    {
      std::lock_guard lock(registry_lock);
      pages_ = BuildPages();
    }
    for (int i = 0; i < int(pages_.size()); ++i)
      if (pages_[size_t(i)].name == "Display") page_ = i;
    // whatever is held as the menu opens isn't a press in it
    pad_held_ = ReadPads();
    pad_ = opened_by_pad.exchange(false);
  }
  ~Menu() override {
    if (!changed_.empty()) REXLOG_INFO("[settings] {} setting(s) changed, saved to {}", changed_.size(), hooks_.config.string());
    // a Guide press that closed the menu isn't one that opens the next
    opened_by_pad = false;
  }

  void Dismiss() {
    if (!capture_) Close();
  }
  bool BindingKey() const { return capture_; }

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  // what's on screen: search results, an open group, or the page itself
  std::vector<Row>& Rows() {
    if (!query_.empty()) return found_;
    if (!stack_.empty()) return stack_.back().rows;
    return pages_[size_t(page_)].rows;
  }
  const Page& CurrentPage() const { return pages_[size_t(page_)]; }

  // index into the row's choices of the current value, or -1 when it holds something the page doesn't offer
  static int Current(const Row& row) {
    const std::string now = rex::cvar::GetFlagByName(row.cvar);
    for (int i = 0; i < int(row.choices.size()); ++i) {
      const std::string& value = row.choices[size_t(i)].value;
      const bool same = row.type == rex::cvar::FlagType::Boolean
                            ? rex::string::from_string<bool>(now, false) == (value == "true")
                            : now == value;
      if (same) return i;
    }
    return -1;
  }
  static std::string Shown(const Row& row) {
    if (row.kind == Kind::kChoices) {
      const int cur = Current(row);
      return cur >= 0 ? row.choices[size_t(cur)].shown : rex::cvar::GetFlagByName(row.cvar);
    }
    if (row.kind == Kind::kNumber && row.type == rex::cvar::FlagType::Double)
      return Number(std::strtod(rex::cvar::GetFlagByName(row.cvar).c_str(), nullptr));
    if (row.kind == Kind::kGroup) return std::to_string(row.members.size());
    if (row.kind == Kind::kNote) return {};
    return rex::cvar::GetFlagByName(row.cvar);
  }
  // every change goes into the file as it's made: the window can be closed with the menu still open, and that
  // ends the program without running anything
  bool Set(const Row& row, const std::string& value, bool back_to_default = false) {
    if (!rex::cvar::SetFlagByName(row.cvar, value)) return false;
    changed_[row.cvar] = back_to_default;
    std::lock_guard lock(registry_lock);
    Save(hooks_.config, changed_);
    return true;
  }
  // what the setting is when nothing in the file sets it: bardown's own default, else the runtime's
  std::string Fallback(const Row& row) const {
    std::string ours = hooks_.fallback ? hooks_.fallback(row.cvar) : std::string();
    return ours.empty() ? row.fallback : ours;
  }
  void Step(const Row& row, int dir) {
    if (row.kind == Kind::kChoices) {
      const int n = int(row.choices.size()), cur = Current(row);
      const int next = cur < 0 ? (dir > 0 ? 0 : n - 1) : (cur + dir + n) % n;
      Set(row, row.choices[size_t(next)].value);
    } else if (row.kind == Kind::kNumber) {
      double v = std::strtod(rex::cvar::GetFlagByName(row.cvar).c_str(), nullptr) + row.step * dir;
      if (row.lo) v = std::max(v, *row.lo);
      if (row.hi) v = std::min(v, *row.hi);
      if (row.type == rex::cvar::FlagType::Double) {
        std::string text = Number(v);
        const double shown = std::strtod(text.c_str(), nullptr);
        if ((row.lo && shown < *row.lo) || (row.hi && shown > *row.hi)) {
          char b[32];
          std::snprintf(b, sizeof b, "%.17g", v);
          text = b;
        }
        Set(row, text);
      } else
        Set(row, std::to_string(std::llround(v)));
    }
  }
  // A, Enter, a click: what "change" means for the row
  void Act(const Row& row, bool keyboard) {
    switch (row.kind) {
      case Kind::kGroup:
        Open(row);
        break;
      case Kind::kKey:
        capture_ = true;
        break;
      case Kind::kText:
        if (keyboard) StartEdit(row);
        break;
      case Kind::kNumber:
        if (keyboard)
          StartEdit(row);
        else
          Step(row, +1);
        break;
      case Kind::kChoices:
        Step(row, +1);
        break;
      case Kind::kNote:
        break;
    }
  }
  void Reset(const Row& row) {
    if (!row.cvar.empty()) Set(row, Fallback(row), true);
  }
  void Open(const Row& group) {
    std::vector<Row> rows;
    {
      std::lock_guard lock(registry_lock);
      rows = Folder(group.members, group.depth, group.what);
    }
    if (rows.empty()) return;
    stack_.push_back({group.label, std::move(rows), pick_, top_});
    pick_ = top_ = 0;
  }
  void Back() {
    pick_ = stack_.back().pick;
    top_ = stack_.back().top;
    stack_.pop_back();
  }
  void Turn(int dir) {
    const int n = int(pages_.size());
    page_ = (page_ + dir + n) % n;
    stack_.clear();
    query_.clear();
    found_.clear();
    typing_ = editing_ = capture_ = false;
    pick_ = top_ = 0;
  }
  void Search() {
    std::lock_guard lock(registry_lock);
    found_.clear();
    const std::string q = Lower(query_);
    for (const std::string& name : CurrentPage().pool) {
      if (found_.size() >= 400) break;
      if (Lower(name).find(q) == std::string::npos) continue;
      if (auto row = FromRegistry(name)) found_.push_back(std::move(*row));
    }
    pick_ = top_ = 0;
  }
  void StartEdit(const Row& row) {
    editing_ = true;
    edit_ = rex::cvar::GetFlagByName(row.cvar);
    edit_bad_ = false;
  }
  // B, Esc, F1: the panel zooms out and fades, then the menu goes
  void Close() {
    if (closing_at_ < 0) closing_at_ = ImGui::GetTime();
  }
  // what was drawn from vertex v0 to v1, zoomed about the screen's middle,
  // faded and dimmed: the opening and closing are the game's own (logs/live/f1/transition)
  void Shape(int v0, int v1, float zoom, float alpha, float bright) const;

  void Input(ImGuiIO& io);
  void TypeInto(const ImGuiIO& io, std::string& text);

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
  float Glyph(float x, float y, const char* letter, ImU32 col) const;

  const Fonts& f_;
  Hooks hooks_;
  std::vector<Page> pages_;
  std::map<std::string, bool> changed_;  // true: put back to the default
  int page_ = 0, pick_ = 0, top_ = 0;
  // the groups opened, each with where the list it was opened from stood
  struct Level {
    std::string name;
    std::vector<Row> rows;
    int pick = 0, top = 0;
  };
  std::vector<Level> stack_;
  std::vector<Row> found_;
  std::string query_;
  bool typing_ = false;    // keys go into the search
  bool editing_ = false;   // keys go into the picked row's value
  bool edit_bad_ = false;  // the typed value was refused
  std::string edit_;
  bool capture_ = false;  // the next key becomes the picked row's key
  bool pad_ = false;      // the last thing touched was a pad: the legend shows its buttons
  uint32_t pad_held_ = 0;
  std::array<float, 4> pad_repeat_{};  // per direction: time held
  bool b_down_ = false, esc_down_ = false;
  ImDrawList* dl_ = nullptr;
  ImVec2 origin_;
  float s_ = 1;
  bool logged_atlas_ = false;
  double opened_at_ = -1, closing_at_ = -1;
  bool gone_ = false;
};

void Menu::Gradient(float x0, float y0, float x1, float y1, const ImU32* stops, int n) const {
  const float band = (y1 - y0) / float(n - 1);
  for (int i = 0; i + 1 < n; ++i) {
    const float a = y0 + band * float(i), b = i + 2 == n ? y1 : a + band;
    dl_->AddRectFilledMultiColor(P(x0, a), P(x1, b), stops[i], stops[i], stops[i + 1], stops[i + 1]);
  }
}

void Menu::Shape(int v0, int v1, float zoom, float alpha, float bright) const {
  if (zoom == 1 && alpha == 1 && bright == 1) return;
  const ImVec2 mid = {ImGui::GetIO().DisplaySize.x / 2, ImGui::GetIO().DisplaySize.y / 2};
  for (int i = v0; i < v1; ++i) {
    ImDrawVert& v = dl_->VtxBuffer[i];
    v.pos = {mid.x + (v.pos.x - mid.x) * zoom, mid.y + (v.pos.y - mid.y) * zoom};
    const auto channel = [&](int shift, float k) {
      return ImU32(std::lround(float(v.col >> shift & 0xFF) * k)) << shift;
    };
    v.col = channel(IM_COL32_R_SHIFT, bright) | channel(IM_COL32_G_SHIFT, bright) | channel(IM_COL32_B_SHIFT, bright) |
            channel(IM_COL32_A_SHIFT, alpha);
  }
}

// a light keycap like the game's LB/RB plates; returns where the next thing goes
float Menu::Key(float x, float y, const char* label) const {
  const float w = std::max(Width(f_.key, label) + 26.0f, 44.0f);
  dl_->AddRectFilled(P(x, y), P(x + w, y + 44), kKey, S(8));
  Text(f_.key, x + (w - Width(f_.key, label)) / 2, y + 6, kTextPicked, label);
  return x + w;
}

// a round face button
float Menu::Glyph(float x, float y, const char* letter, ImU32 col) const {
  constexpr float r = 21;
  dl_->AddCircleFilled(P(x + r, y + r), S(r), col, 32);
  Text(f_.key, x + r - Width(f_.key, letter) / 2, y + 3, IM_COL32_WHITE, letter);
  return x + 2 * r;
}

void Menu::TypeInto(const ImGuiIO& io, std::string& text) {
  for (ImWchar c : io.InputQueueCharacters)
    if (c >= 0x20 && c < 0x7F && text.size() < 120) text += char(c);
  if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !text.empty()) text.pop_back();
}

void Menu::Input(ImGuiIO& io) {
  std::vector<Row>& rows = Rows();
  const int n = int(rows.size());
  const Row* row = n ? &rows[size_t(pick_)] : nullptr;

  // the pad: presses, and the d-pad repeating while held
  const uint32_t held = ReadPads(), pressed = held & ~pad_held_, released = pad_held_ & ~held;
  pad_held_ = held;
  uint32_t dirs = pressed & (kUp | kDown | kLeft | kRight);
  for (int d = 0; d < 4; ++d) {
    if (!(held & (1u << d))) {
      pad_repeat_[size_t(d)] = 0;
      continue;
    }
    const float before = pad_repeat_[size_t(d)];
    // a long frame isn't a long hold
    pad_repeat_[size_t(d)] += std::min(io.DeltaTime, 0.05f);
    constexpr float kDelay = 0.4f, kRate = 0.08f;
    if (before >= kDelay && std::floor((before - kDelay) / kRate) != std::floor((pad_repeat_[size_t(d)] - kDelay) / kRate))
      dirs |= 1u << d;
    else if (before < kDelay && pad_repeat_[size_t(d)] >= kDelay)
      dirs |= 1u << d;
  }
  if (pressed) pad_ = true;
  if (io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || !io.InputQueueCharacters.empty()) pad_ = false;
  for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END && pad_; ++k)
    if (k < ImGuiKey_GamepadStart && ImGui::IsKeyPressed(ImGuiKey(k), false)) pad_ = false;

  // B and Esc act when let go: closing on the press would hand the game a pad with B still down
  if (pressed & kB) b_down_ = true;
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) esc_down_ = true;
  const bool back = (b_down_ && (released & kB)) || (esc_down_ && ImGui::IsKeyReleased(ImGuiKey_Escape));
  if (released & kB) b_down_ = false;
  if (ImGui::IsKeyReleased(ImGuiKey_Escape)) esc_down_ = false;

  // waiting for a key: the next one pressed is it
  if (capture_) {
    if (back) {
      capture_ = false;
      return;
    }
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_GamepadStart; ++k) {
      if (k == ImGuiKey_Escape || !ImGui::IsKeyPressed(ImGuiKey(k), false)) continue;
      if ((k >= ImGuiKey_LeftCtrl && k <= ImGuiKey_RightSuper)) continue;  // waits for the key they go with
      std::string name = rex::ui::VirtualKeyToString(rex::ui::ImGuiKeyToVirtualKey(ImGuiKey(k)));
      if (name.empty()) continue;
      if (row && row->combos)
        name = std::string(io.KeyCtrl ? "Ctrl+" : "") + (io.KeyAlt ? "Alt+" : "") + (io.KeyShift ? "Shift+" : "") + name;
      if (row) Set(*row, name);
      capture_ = false;
      break;
    }
    return;
  }

  // typing a value: Enter sets it, Esc leaves it as it was
  if (editing_) {
    TypeInto(io, edit_);
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
      edit_bad_ = !row || !Set(*row, edit_);
      if (!edit_bad_) editing_ = false;
    }
    if (back) editing_ = false;
    return;
  }

  if (typing_) {
    const std::string before = query_;
    TypeInto(io, query_);
    if (query_ != before) {
      Search();
      return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
      typing_ = false;
      return;
    }
  } else if (!CurrentPage().pool.empty() &&
             (ImGui::IsKeyPressed(ImGuiKey_Slash, false) ||
              (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)))) {
    typing_ = true;
    return;
  }

  if (back) {
    // backing out one level at a time: the search, the open group, then the menu
    if (typing_ || !query_.empty()) {
      typing_ = false;
      query_.clear();
      found_.clear();
      pick_ = top_ = 0;
    } else if (!stack_.empty()) {
      Back();
    } else {
      Close();
    }
    return;
  }

  if ((pressed & kRB) || ImGui::IsKeyPressed(ImGuiKey_PageDown, false) ||
      (!typing_ && ImGui::IsKeyPressed(ImGuiKey_E, false))) {
    Turn(+1);
    return;
  }
  if ((pressed & kLB) || ImGui::IsKeyPressed(ImGuiKey_PageUp, false) ||
      (!typing_ && ImGui::IsKeyPressed(ImGuiKey_Q, false))) {
    Turn(-1);
    return;
  }
  if (!row) return;
  if ((dirs & kDown) || ImGui::IsKeyPressed(ImGuiKey_DownArrow)) pick_ = (pick_ + 1) % n;
  if ((dirs & kUp) || ImGui::IsKeyPressed(ImGuiKey_UpArrow)) pick_ = (pick_ + n - 1) % n;
  row = &rows[size_t(pick_)];
  if ((dirs & kRight) || ImGui::IsKeyPressed(ImGuiKey_RightArrow)) Step(*row, +1);
  if ((dirs & kLeft) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) Step(*row, -1);
  if (pressed & kA) Act(*row, false);
  if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) Act(*row, true);
  if (!typing_ && ImGui::IsKeyPressed(ImGuiKey_Space, false)) Act(*row, false);
  if ((pressed & kY) || (!typing_ && ImGui::IsKeyPressed(ImGuiKey_Delete, false))) Reset(*row);
  if (io.MouseWheel != 0) pick_ = std::clamp(pick_ - int(io.MouseWheel * 3), 0, n - 1);
}

void Menu::OnDraw(ImGuiIO& io) {
  if (gone_) return;
  if (pages_.empty() || (closing_at_ >= 0 && ImGui::GetTime() - closing_at_ >= kCloseTime)) {
    gone_ = true;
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
  // the window only hands over typed characters while ImGui says a text field is open; this menu draws its own
  if (typing_ || editing_) ImGui::GetCurrentContext()->PlatformImeData.WantTextInput = true;

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::Begin("##nhl_settings", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
  dl_ = ImGui::GetWindowDrawList();
  s_ = io.DisplaySize.y / 1440.0f;
  origin_ = {(io.DisplaySize.x - S(2560)) / 2, 0};
  const int dim0 = dl_->VtxBuffer.Size;
  dl_->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 170));

  page_ = std::clamp(page_, 0, int(pages_.size()) - 1);
  pick_ = std::clamp(pick_, 0, std::max(int(Rows().size()) - 1, 0));
  if (closing_at_ < 0) Input(io);

  const Page& page = CurrentPage();
  std::vector<Row>& rows = Rows();
  pick_ = std::clamp(pick_, 0, std::max(int(rows.size()) - 1, 0));

  constexpr float L = 560, R = 2000, T = 150, B = 1190;
  // what's drawn is marked in runs, for the opening and closing: the panel, what's on it, the legend
  const int panel0 = dl_->VtxBuffer.Size, c0 = dl_->CmdBuffer.Size;
  // header strip with the trail: "SETTINGS / DISPLAY", "SETTINGS / NHL 14 / SKATING"
  Gradient(L, T, R, T + 92, kHeader, 3);
  const int text0 = dl_->VtxBuffer.Size;
  std::string trail = "SETTINGS / ", last = Upper(page.name);
  if (!query_.empty() || !stack_.empty()) {
    trail += last + (stack_.size() > 1 && query_.empty() ? " / ... / " : " / ");
    last = query_.empty() ? Upper(stack_.back().name) : "SEARCH";
  }
  Text(f_.crumb, L + 80, T + 26, kCrumb, trail.c_str());
  Text(f_.crumb_bold, L + 80 + Width(f_.crumb, trail.c_str()), T + 20, kCrumbBold, last.c_str());
  // the search, on the header's right end
  if (typing_ || !query_.empty()) {
    const std::string shown = query_ + (typing_ && std::fmod(ImGui::GetTime(), 1.0) < 0.5 ? "|" : " ");
    Text(f_.crumb, R - 80 - Width(f_.crumb, shown.c_str()), T + 26, kCrumbBold, shown.c_str());
  }
  const int panel1 = dl_->VtxBuffer.Size;
  Gradient(L, T + 92, R, B, kPanel, 4);
  dl_->AddLine(P(L, B), P(R, B), kEdge, S(4));
  const int text1 = dl_->VtxBuffer.Size;

  // pages: LB < Picture Display ... > RB, the open one bright and underlined
  const ImVec2 mouse = io.MousePos;
  const auto hit = [&](float x0, float y0, float x1, float y1) {
    const ImVec2 a = P(x0, y0), b = P(x1, y1);
    return mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y;
  };
  const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !capture_ && !editing_ && closing_at_ < 0;
  float x = Key(L + 80, T + 140, pad_ ? "LB" : "Q") + 30;
  for (int i = 0; i < int(pages_.size()); ++i) {
    const bool on = i == page_;
    const Face& face = on ? f_.page_on : f_.page;
    const char* name = pages_[size_t(i)].name.c_str();
    const float w = Width(face, name);
    Text(face, x, T + 142, on ? kText : kOff, name);
    if (on) dl_->AddRectFilled(P(x, T + 192), P(x + w, T + 197), kText);
    if (click && hit(x, T + 134, x + w, T + 200) && i != page_) {
      Turn(i - page_);
      ImGui::End();
      return;
    }
    x += w + 44;
  }
  Key(x - 14, T + 140, pad_ ? "RB" : "E");

  // the rows: name on the left, < value > on the right, the picked one on the game's silver bar. a long list
  // scrolls under a fixed window of rows
  constexpr float top0 = T + 260, pitch = 54, vx = R - 230;
  constexpr int kShown = 11;
  const int n = int(rows.size());
  top_ = std::clamp(top_, 0, std::max(n - kShown, 0));
  if (pick_ < top_) top_ = pick_;
  if (pick_ >= top_ + kShown) top_ = pick_ - kShown + 1;
  for (int i = top_; i < std::min(n, top_ + kShown); ++i) {
    const Row& row = rows[size_t(i)];
    const float top = top0 + pitch * float(i - top_);
    if (hit(L + 10, top - 3, R - 60, top + 48) && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || click) &&
        !editing_ && !capture_ && closing_at_ < 0)
      pick_ = i;
    const bool picked = i == pick_;
    if (picked) {
      Gradient(L + 10, top - 3, R - 60, top + 48, kPicked, 3);
      if (pad_ && row.kind != Kind::kNote) Glyph(L + 26, top + 3, "A", kPadA);
    }
    const ImU32 col = row.kind == Kind::kNote ? kOff : picked ? kTextPicked : kText;
    dl_->PushClipRect(P(L + 84, top - 3), P(vx - 80, top + 48), true);
    Text(f_.row, L + 84, top + 2, col, row.label.c_str());
    dl_->PopClipRect();

    std::string shown = Shown(row);
    if (picked && capture_) shown = "Press a key";
    if (picked && editing_) shown = edit_ + (std::fmod(ImGui::GetTime(), 1.0) < 0.5 ? "|" : " ");
    const ImU32 vcol = picked && editing_ && edit_bad_ ? kPadB : col;
    const float w = Width(f_.row, shown.c_str());
    if ((row.kind == Kind::kChoices || row.kind == Kind::kNumber) && !(picked && editing_)) {
      dl_->AddTriangleFilled(P(vx - 60, top + 25), P(vx - 40, top + 12), P(vx - 40, top + 38), col);
      dl_->AddTriangleFilled(P(vx + 110, top + 25), P(vx + 90, top + 12), P(vx + 90, top + 38), col);
      Text(f_.row, vx + (120 - w) / 2 - 30, top + 2, col, shown.c_str());
    } else if (row.kind == Kind::kGroup) {
      dl_->AddTriangleFilled(P(R - 90, top + 25), P(R - 110, top + 12), P(R - 110, top + 38), col);
      Text(f_.row, R - 140 - w, top + 2, picked ? kTextPicked : kOff, shown.c_str());
    } else {
      dl_->PushClipRect(P(vx - 400, top - 3), P(R - 70, top + 48), true);
      Text(f_.row, std::max(R - 90 - w, vx - 400), top + 2, vcol, shown.c_str());
      dl_->PopClipRect();
    }
    if (click && hit(L + 10, top - 3, R - 60, top + 48) && !editing_) {
      if (row.kind == Kind::kChoices || row.kind == Kind::kNumber) {
        if (hit(vx - 70, top - 3, vx - 25, top + 48))
          Step(row, -1);
        else if (hit(vx + 80, top - 3, vx + 125, top + 48))
          Step(row, +1);
        else
          Act(row, true);
      } else {
        Act(row, true);
      }
      if (row.kind == Kind::kGroup) {
        // the list (and the level holding it) just changed under the loop: drawn next frame
        ImGui::End();
        return;
      }
    }
  }
  if (n == 0)
    Text(f_.row, L + 84, top0 + 2, kOff, query_.empty() ? "Nothing here." : "Nothing matches.");
  // where the window sits in a long list
  if (n > kShown) {
    const float h = pitch * kShown, bar = std::max(h * kShown / float(n), 30.0f);
    const float y = top0 - 3 + (h - bar) * float(top_) / float(n - kShown);
    dl_->AddRectFilled(P(R - 44, top0 - 3), P(R - 38, top0 - 3 + h), kRule, S(3));
    dl_->AddRectFilled(P(R - 44, y), P(R - 38, y + bar), kHelp, S(3));
  }

  // what the picked row does, and when a change counts
  const float hy = top0 + pitch * float(std::min(std::max(n, 1), kShown)) + 36;
  dl_->AddLine(P(L + 80, hy), P(R - 80, hy), kRule, S(2));
  if (n > 0) {
    const Row& row = rows[size_t(std::min(pick_, n - 1))];
    std::string help = row.help;
    if (!row.cvar.empty()) {
      if (row.kind == Kind::kNumber || row.kind == Kind::kText || row.kind == Kind::kKey)
      {
        const std::string fallback = Fallback(row);
        help += " Default " +
                (fallback.empty()                             ? std::string("empty")
                 : row.type == rex::cvar::FlagType::Double ? Number(std::strtod(fallback.c_str(), nullptr))
                                                             : fallback) +
                ".";
      }
      if (row.lo && row.hi) help += " From " + Number(*row.lo) + " to " + Number(*row.hi) + ".";
      help += row.restart ? " Takes effect the next time bardown starts." : " Takes effect at once.";
    }
    Text(f_.help, L + 80, hy + 22, kHelp, help.c_str(), R - L - 160);
  }

  const int legend0 = dl_->VtxBuffer.Size;
  // legend and the bottom bar, full width like the game's, the legend from the screen's left edge
  const float sw = io.DisplaySize.x / s_, sx = -origin_.x / s_;
  Gradient(sx, 1205, sx + sw, 1278, kLegend, 3);
  const Row* row = n ? &rows[size_t(std::min(pick_, n - 1))] : nullptr;
  const char* change = !row ? nullptr
                       : row->kind == Kind::kGroup ? "Open"
                       : row->kind == Kind::kKey   ? "Set key"
                       : row->kind == Kind::kNote  ? nullptr
                       : row->kind == Kind::kText  ? (pad_ ? nullptr : "Type")
                       : row->kind == Kind::kNumber && !pad_ ? "Type"
                                                             : "Change";
  const bool fixed = row && !row->cvar.empty() && row->kind != Kind::kGroup;
  struct Item {
    const char* key = "";
    ImU32 glyph = 0;  // 0: a keycap
    const char* label = "";
  };
  std::vector<Item> items;
  const char* back = !stack_.empty() || !query_.empty() ? "Back" : "Close";
  if (capture_ || editing_) {
    items = {{pad_ ? "B" : "Esc", pad_ ? kPadB : 0, "Cancel"}};
    if (editing_) items.push_back({"Enter", 0, "Set"});
  } else if (pad_) {
    items.push_back({"B", kPadB, back});
    if (change) items.push_back({"A", kPadA, change});
    if (fixed) items.push_back({"Y", kPadY, "Default"});
  } else {
    items.push_back({"Esc", 0, back});
    if (change) items.push_back({"Enter", 0, change});
    if (fixed) items.push_back({"Del", 0, "Default"});
    if (!typing_) items.push_back({"Q / E", 0, "Page"});
    if (!page.pool.empty() && !typing_) items.push_back({"/", 0, "Search"});
  }
  float lx = sx + 190;
  for (const Item& item : items) {
    lx = (item.glyph ? Glyph(lx, 1221, item.key, item.glyph) : Key(lx, 1220, item.key)) + 16;
    Text(f_.legend, lx, 1216, kLegendText, item.label);
    lx += Width(f_.legend, item.label) + 70;
  }
  Gradient(sx, 1278, sx + sw, 1355, kBrandBar, 2);
  Text(f_.brand, sx + 190, 1290, kBrand, "bardown");

  // opening (measured off the game's Visual Settings screen at 30 a second): the panel snaps in from 1.16 over
  // two frames, what's on it shows on the fourth frame at 1.5 and settles to 1.0 by the twelfth, close to
  // linear; the legend brightens from 61% to full, faster toward the end. closing: everything zooms out about
  // the middle to ~1.4, ease-in, and fades, in 0.15 s
  const double now = ImGui::GetTime();
  if (opened_at_ < 0) opened_at_ = now;
  const float t = float(now - opened_at_);
  const auto ramp = [](float x) { return std::clamp(x, 0.0f, 1.0f); };
  float panel_zoom = 1.16f - 0.16f * ramp(t / 0.066f);
  float text_zoom = 1.5f - 0.5f * ramp((t - 0.133f) / 0.267f);
  const float text_alpha = t < 0.133f ? 0.0f : 1.0f;
  const float legend = 0.635f + 0.365f * ramp(t / 0.233f) * ramp(t / 0.233f);
  float alpha = 1;
  if (closing_at_ >= 0) {
    const float u = ramp(float(now - closing_at_) / float(kCloseTime));
    panel_zoom *= 1 + 0.6f * u * u * u;
    text_zoom *= 1 + 0.6f * u * u * u;
    alpha = 1 - u * u * (3 - 2 * u);
  }
  const int end = dl_->VtxBuffer.Size;
  Shape(dim0, panel0, 1, alpha, 1);
  Shape(panel0, text0, panel_zoom, alpha, 1);
  Shape(text0, panel1, text_zoom, alpha * text_alpha, 1);
  Shape(panel1, text1, panel_zoom, alpha, 1);
  Shape(text1, legend0, text_zoom, alpha * text_alpha, 1);
  Shape(legend0, end, 1, alpha, legend);
  // clip rects (the row names') follow the text; never outside the screen
  for (int i = c0; i < dl_->CmdBuffer.Size; ++i) {
    ImVec4& r = dl_->CmdBuffer[i].ClipRect;
    const float cx = io.DisplaySize.x / 2, cy = io.DisplaySize.y / 2;
    r = {std::max(cx + (r.x - cx) * text_zoom, 0.0f), std::max(cy + (r.y - cy) * text_zoom, 0.0f),
         std::min(cx + (r.z - cx) * text_zoom, io.DisplaySize.x), std::min(cy + (r.w - cy) * text_zoom, io.DisplaySize.y)};
  }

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

bool Classic() { return REXCVAR_GET(settings_classic); }

void WatchPadButton(std::function<void()> toggle) {
  static std::function<void()> on;
  on = std::move(toggle);
  const bool ok = SDL_AddEventWatch(
      [](void*, SDL_Event* e) {
        if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN &&
            (e->gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE || e->gbutton.button == SDL_GAMEPAD_BUTTON_TOUCHPAD ||
             e->gbutton.button == SDL_GAMEPAD_BUTTON_MISC1)) {
          opened_by_pad = true;
          on();
        }
        return true;
      },
      nullptr);
  if (!ok) REXLOG_WARN("[settings] the pad's menu button isn't watched: {}", SDL_GetError());
}

void Dismiss(rex::ui::ImGuiDialog* menu) { static_cast<Menu*>(menu)->Dismiss(); }

bool BindingKey(const rex::ui::ImGuiDialog* menu) { return static_cast<const Menu*>(menu)->BindingKey(); }

std::mutex& RegistryLock() { return registry_lock; }

std::unique_ptr<rex::ui::ImGuiDialog> Create(rex::ui::ImGuiDrawer* drawer, const Fonts& fonts, Hooks hooks) {
  return std::make_unique<Menu>(drawer, fonts, std::move(hooks));
}

}  // namespace bardown::f1
