#include "mods.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <utility>

#include <rex/filesystem.h>
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/logging.h>
#include <rex/string/utf8.h>

namespace bardown::mods {
namespace {

namespace fs = std::filesystem;
using rex::filesystem::Device;
using rex::filesystem::Entry;
using rex::filesystem::HostPathDevice;

// cache: answered by each layer in turn, [0] = the game's writable folder, then mods from the winner down. an
// entry belongs to the layer it came from, so opening a mod's file for writing, deleting or renaming it is
// refused by that layer (sdk/bardown-sdk.patch makes OpenFile ask for whole paths, so a folder two layers
// share still finds the files of both)
class OverlayDevice final : public Device {
 public:
  OverlayDevice(std::string_view mount_path, std::vector<std::unique_ptr<HostPathDevice>> layers)
      : Device(mount_path), layers_(std::move(layers)) {}

  bool Initialize() override { return true; }
  bool is_read_only() const override { return false; }
  void Dump(rex::string::StringBuffer* out) override {
    for (auto& layer : layers_) layer->Dump(out);
  }
  Entry* ResolvePath(std::string_view path) override {
    for (auto& layer : layers_)
      if (Entry* entry = layer->ResolvePath(path)) return entry;
    return nullptr;
  }

  const std::string& name() const override { return layers_[0]->name(); }
  uint32_t attributes() const override { return layers_[0]->attributes(); }
  uint32_t component_name_max_length() const override { return layers_[0]->component_name_max_length(); }
  uint32_t total_allocation_units() const override { return layers_[0]->total_allocation_units(); }
  uint32_t available_allocation_units() const override { return layers_[0]->available_allocation_units(); }
  uint32_t sectors_per_allocation_unit() const override { return layers_[0]->sectors_per_allocation_unit(); }
  uint32_t bytes_per_sector() const override { return layers_[0]->bytes_per_sector(); }

 private:
  std::vector<std::unique_ptr<HostPathDevice>> layers_;
};

// "my-roster", "my-roster/", "mods\my-roster" all name the same folder
std::string FolderName(std::string line) {
  const auto trim = [](std::string& t) {
    const auto blank = [](unsigned char c) { return std::isspace(c) != 0; };
    t.erase(std::find_if_not(t.rbegin(), t.rend(), blank).base(), t.end());
    t.erase(t.begin(), std::find_if_not(t.begin(), t.end(), blank));
  };
  trim(line);
  while (!line.empty() && (line.back() == '/' || line.back() == '\\')) line.pop_back();
  if (const auto slash = line.find_last_of("/\\"); slash != std::string::npos) line.erase(0, slash + 1);
  trim(line);
  return line;
}

bool LessNoCase(const std::string& a, const std::string& b) {
  return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
    return std::tolower(x) < std::tolower(y);
  });
}

// the game's paths don't care about case, so neither do conflicts
std::string Key(const fs::path& relative) {
  std::string key = rex::path_to_utf8(relative);
  std::replace(key.begin(), key.end(), '\\', '/');
  std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return key;
}

std::vector<std::string> Files(const fs::path& root) {
  std::vector<std::string> keys;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec))
    if (it->is_regular_file(ec)) keys.push_back(Key(it->path().lexically_relative(root)));
  return keys;
}

// one line per mod, then every path more than one layer has, and who gets it
void LogLayers(const fs::path& guest_dir, const std::vector<fs::path>& order) {
  const auto guest_files = Files(guest_dir);
  const std::set<std::string> guest(guest_files.begin(), guest_files.end());
  std::map<std::string, std::string> owner;
  for (size_t i = 0; i < order.size(); ++i) {
    const std::string mod = rex::path_to_utf8(order[i].filename());
    const auto files = Files(order[i]);
    REXLOG_INFO("[mods] {}. {} ({} files)", i + 1, mod, files.size());
    for (const auto& file : files) {
      if (guest.contains(file))
        REXLOG_WARN("[mods] {}: the game's own copy in {} hides {}'s", file, rex::path_to_utf8(guest_dir), mod);
      auto [it, added] = owner.try_emplace(file, mod);
      if (!added) {
        REXLOG_INFO("[mods] {}: {} wins over {}", file, mod, it->second);
        it->second = mod;
      }
    }
  }
}

}  // namespace

std::vector<fs::path> LoadOrder(const fs::path& mods_dir) {
  std::vector<std::string> folders;
  std::error_code ec;
  for (auto it = fs::directory_iterator(mods_dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    if (auto name = rex::path_to_utf8(it->path().filename()); it->is_directory(ec) && !name.starts_with('.'))
      folders.push_back(std::move(name));
  std::sort(folders.begin(), folders.end(), LessNoCase);

  std::vector<std::string> listed;
  if (std::ifstream in(mods_dir / "order.txt"); in) {
    for (std::string line; std::getline(in, line);) {
      if (line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);  // notepad's byte order mark
      line = FolderName(line.substr(0, line.find('#')));
      if (line.empty()) continue;
      auto folder = std::find_if(folders.begin(), folders.end(),
                                 [&](const std::string& f) { return rex::string::utf8_equal_case(f, line); });
      if (folder == folders.end()) {
        REXLOG_WARN("[mods] order.txt names {}, but there's no folder by that name", line);
        continue;
      }
      std::erase(listed, *folder);  // listed twice: the later line counts
      listed.push_back(*folder);
    }
  }

  std::vector<fs::path> order;
  for (const auto& folder : folders)
    if (std::find(listed.begin(), listed.end(), folder) == listed.end()) order.push_back(mods_dir / folder);
  std::transform(listed.begin(), listed.end(), std::back_inserter(order),
                 [&](const std::string& folder) { return mods_dir / folder; });
  return order;
}

std::unique_ptr<Device> MountCache(std::string_view mount_path, const fs::path& guest_dir, const fs::path& mods_dir) {
  auto guest = std::make_unique<HostPathDevice>(mount_path, guest_dir, /*read_only=*/false);
  if (!guest->Initialize()) return nullptr;
  const auto order = LoadOrder(mods_dir);
  if (order.empty()) return guest;

  std::vector<std::unique_ptr<HostPathDevice>> layers;
  layers.push_back(std::move(guest));
  std::vector<fs::path> mounted;
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    auto mod = std::make_unique<HostPathDevice>(mount_path, *it, /*read_only=*/true);
    if (!mod->Initialize()) {
      REXLOG_ERROR("[mods] {} couldn't be opened, left out", rex::path_to_utf8(*it));
      continue;
    }
    layers.push_back(std::move(mod));
    mounted.insert(mounted.begin(), *it);
  }
  LogLayers(guest_dir, mounted);
  return std::make_unique<OverlayDevice>(mount_path, std::move(layers));
}

}  // namespace bardown::mods
