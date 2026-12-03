#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "zip_overlay.h"

// Mods folder: loose files that the game finds in one of its own archives, without the archive on disk changing.
// The archive's bytes up to its central directory are served as they are; after them come the mod files (stored,
// read from disk when the game asks for them), then a central directory in which a mod file with the name of an
// existing entry takes that entry's place and every other mod file is a new entry, then the end record.
namespace mua::mods {

// The folder next to the programs: mods\<game key>\ mirrors the game's own paths (actors\..., data\...).
inline constexpr char kModsFolder[] = "mods";

struct ModFile {
  std::string name;            // the entry name: lower case, forward slashes
  std::filesystem::path path;  // where its bytes are
  uint64_t size = 0;
  uint32_t crc = 0;
};

struct Segment {
  uint64_t offset = 0;   // in the served archive
  uint64_t size = 0;
  int file = -1;         // index into Overlay::files, or -1 for bytes of Overlay::memory
  size_t memory_offset = 0;
};

struct Overlay {
  uint64_t prefix_size = 0;  // bytes [0, prefix_size) are the original archive's
  std::vector<uint8_t> memory;
  std::vector<Segment> segments;  // ascending, contiguous from prefix_size to the end
  std::vector<ModFile> files;
  uint64_t total_size = 0;
  size_t replaced = 0;
  size_t added = 0;

  uint64_t size() const { return total_size; }
};

// The entry name of a file found at `relative` under the mods folder.
std::string EntryName(std::string_view relative);

// Notes and tool files a mod's folder may carry are not game files.
bool IsModFile(std::string_view entry_name);

// The files whose name is among the given names (an archive's entries), or with absent the ones whose name is not.
std::vector<ModFile> FilesFor(const std::vector<ModFile>& files, const std::vector<std::string_view>& names, bool absent);

uint32_t Crc32Update(uint32_t crc, std::span<const uint8_t> data);
inline constexpr uint32_t kCrc32Init = 0;

// Nullopt when the result would not fit a ZIP without ZIP64 (4 GiB, 65535 entries) or two files share a name.
std::optional<Overlay> BuildOverlay(const zip::Directory& directory, std::vector<ModFile> files);

using ReadFile = std::function<bool(const ModFile& file, uint64_t offset, std::span<uint8_t> out)>;

bool ReadOverlay(const Overlay& overlay, const zip::ReadAt& original, const ReadFile& file, uint64_t offset,
                 std::span<uint8_t> out);

}  // namespace mua::mods
