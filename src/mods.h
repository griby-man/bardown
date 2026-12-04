#pragma once

// mods: folders under <bardown folder>/mods, each laid out like the game's cache: (db/nhlng.db, ...). they're
// read-only layers over cache:, under the game's own writable folder, so the game always reads back what it
// wrote. load order: mods/order.txt, one folder per line, a later line wins; folders it doesn't list load first,
// alphabetically. # starts a comment

#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

#include <rex/filesystem/device.h>

namespace bardown::mods {

// lowest priority first
std::vector<std::filesystem::path> LoadOrder(const std::filesystem::path& mods_dir);

// the device for cache:. no mods -> the plain writable folder, as before
std::unique_ptr<rex::filesystem::Device> MountCache(std::string_view mount_path, const std::filesystem::path& guest_dir,
                                                    const std::filesystem::path& mods_dir);

}  // namespace bardown::mods
