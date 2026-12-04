#include "big_file.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <string>

namespace bardown::big {
namespace {

uint32_t U32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint16_t U16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

std::string Normal(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
    return c == '\\' ? '/' : char(std::tolower(c));
  });
  return out;
}

// a fixed slot: text up to the first nul
std::string Slot(const std::vector<uint8_t>& d, size_t at, size_t n) {
  const auto* p = reinterpret_cast<const char*>(d.data() + at);
  return std::string(p, std::find(p, p + n, '\0'));
}

bool Read(std::ifstream& in, uint64_t at, size_t n, std::vector<uint8_t>& out) {
  out.resize(n);
  in.seekg(std::streamoff(at));
  return bool(in.read(reinterpret_cast<char*>(out.data()), std::streamsize(n)));
}

}  // namespace

std::optional<std::vector<uint8_t>> ReadEntry(const std::filesystem::path& archive, std::string_view path) {
  std::error_code ec;
  const uint64_t size = std::filesystem::file_size(archive, ec);
  std::ifstream in(archive, std::ios::binary);
  std::vector<uint8_t> head;
  if (ec || !in || size < 0x30 || !Read(in, 0, 0x30, head)) return std::nullopt;
  if (head[0] != 'E' || head[1] != 'B' || head[2] != 0 || head[3] != 3) return std::nullopt;

  const uint32_t count = U32(&head[4]);
  const uint32_t names_at = U32(&head[0x0C]);
  const uint8_t name_slot = head[0x14], folder_slot = head[0x15];
  const uint16_t folder_count = U16(&head[0x16]);
  // the name table and the folder table after it, each padded to 16
  const uint64_t names_size = (uint64_t(count) * name_slot + 15) & ~uint64_t(15);
  const uint64_t tables_end = uint64_t(names_at) + names_size + uint64_t(folder_count) * folder_slot;
  if (name_slot < 3 || 0x30 + uint64_t(count) * 16 > size || tables_end > size) return std::nullopt;

  std::vector<uint8_t> entries, tables;
  if (!Read(in, 0x30, size_t(count) * 16, entries) || !Read(in, names_at, size_t(tables_end - names_at), tables))
    return std::nullopt;

  const std::string want = Normal(path);
  for (uint32_t i = 0; i < count; ++i) {
    const size_t name_at = size_t(i) * name_slot;
    const uint16_t folder = U16(&tables[name_at]);
    std::string name = Slot(tables, name_at + 2, name_slot - 2u);
    if (folder < folder_count) {
      const std::string dir = Slot(tables, size_t(names_size) + size_t(folder) * folder_slot, folder_slot);
      if (!dir.empty()) name = dir + "/" + name;
    }
    if (Normal(name) != want) continue;

    const uint8_t* e = &entries[size_t(i) * 16];
    const uint64_t offset = uint64_t(U32(e)) * 16;
    const uint32_t packed = U32(e + 4), length = U32(e + 8);
    if (packed != 0 || offset + length > size) return std::nullopt;
    std::vector<uint8_t> out;
    if (!Read(in, offset, length, out)) return std::nullopt;
    return out;
  }
  return std::nullopt;
}

}  // namespace bardown::big
