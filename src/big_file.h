#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace bardown::big {

// one file out of an EB archive (every .big on the disc; tools/bigextract.py has the layout). only stored
// entries: nothing on the retail disc is packed. nullopt when the archive or the entry isn't there, or the
// archive doesn't hold together. path compares case-insensitively, '/' or '\'
std::optional<std::vector<uint8_t>> ReadEntry(const std::filesystem::path& archive, std::string_view path);

}  // namespace bardown::big
