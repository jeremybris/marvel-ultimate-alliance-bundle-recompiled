#include "mod_overlay.h"

#include <algorithm>
#include <cstring>
#include <limits>

#include "updater/third_party/miniz/miniz.h"

namespace mua::mods {
namespace {

void Put16(uint8_t* p, uint16_t v) {
  p[0] = uint8_t(v);
  p[1] = uint8_t(v >> 8);
}

void Put32(uint8_t* p, uint32_t v) {
  Put16(p, uint16_t(v));
  Put16(p + 2, uint16_t(v >> 16));
}

void Append16(std::vector<uint8_t>& out, uint16_t v) {
  out.push_back(uint8_t(v));
  out.push_back(uint8_t(v >> 8));
}

void Append32(std::vector<uint8_t>& out, uint32_t v) {
  Append16(out, uint16_t(v));
  Append16(out, uint16_t(v >> 16));
}

constexpr uint16_t kZipVersion = 20;
// 2006-10-24 00:00, the game's release; the title does not read entry times.
constexpr uint16_t kDosTime = 0;
constexpr uint16_t kDosDate = uint16_t(((2006 - 1980) << 9) | (10 << 5) | 24);

bool EndsWith(std::string_view text, std::string_view suffix) {
  return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

}  // namespace

std::string EntryName(std::string_view relative) {
  std::string name(relative);
  for (char& c : name) {
    if (c == '\\') {
      c = '/';
    } else if (c >= 'A' && c <= 'Z') {
      c = char(c - 'A' + 'a');
    }
  }
  while (!name.empty() && name.front() == '/') {
    name.erase(name.begin());
  }
  return name;
}

bool IsModFile(std::string_view entry_name) {
  if (entry_name.empty() || entry_name.size() > 0xFFFF) {
    return false;
  }
  const size_t slash = entry_name.rfind('/');
  const std::string_view leaf = slash == std::string_view::npos ? entry_name : entry_name.substr(slash + 1);
  if (leaf.empty() || leaf.front() == '.') {
    return false;
  }
  // Notes at the top of the folder, and the sources and tool files mods keep beside the game's files.
  if (slash == std::string_view::npos) {
    return false;
  }
  for (std::string_view suffix : {".txt", ".md", ".json", ".xml", ".bat", ".zip", ".7z", ".rar", ".png", ".jpg", ".src"}) {
    if (EndsWith(leaf, suffix)) {
      return false;
    }
  }
  return true;
}

std::vector<ModFile> FilesFor(const std::vector<ModFile>& files, const std::vector<std::string_view>& names, bool absent) {
  std::vector<std::string> folded;
  folded.reserve(names.size());
  for (std::string_view name : names) {
    folded.push_back(EntryName(name));
  }
  std::sort(folded.begin(), folded.end());
  std::vector<ModFile> out;
  for (const ModFile& file : files) {
    const bool present = std::binary_search(folded.begin(), folded.end(), EntryName(file.name));
    if (present != absent) {
      out.push_back(file);
    }
  }
  return out;
}

uint32_t Crc32Update(uint32_t crc, std::span<const uint8_t> data) {
  return uint32_t(mz_crc32(crc, data.data(), data.size()));
}

std::optional<Overlay> BuildOverlay(const zip::Directory& directory, std::vector<ModFile> files) {
  if (directory.end.size() < zip::kEndOfCentralDirectorySize) {
    return std::nullopt;
  }
  constexpr uint64_t kLimit = std::numeric_limits<uint32_t>::max();
  std::sort(files.begin(), files.end(), [](const ModFile& a, const ModFile& b) { return a.name < b.name; });
  for (size_t i = 1; i < files.size(); ++i) {
    if (zip::SameName(files[i - 1].name, files[i].name)) {
      return std::nullopt;
    }
  }

  Overlay overlay;
  overlay.prefix_size = directory.central_offset;
  uint64_t offset = overlay.prefix_size;
  std::vector<uint32_t> local_offsets(files.size());
  const auto add_memory = [&](size_t start) {
    const uint64_t size = overlay.memory.size() - start;
    overlay.segments.push_back({offset, size, -1, start});
    offset += size;
  };

  for (size_t i = 0; i < files.size(); ++i) {
    const ModFile& file = files[i];
    if (offset > kLimit || file.size > kLimit || file.name.empty() || file.name.size() > 0xFFFF) {
      return std::nullopt;
    }
    local_offsets[i] = uint32_t(offset);
    const size_t start = overlay.memory.size();
    Append32(overlay.memory, zip::kLocalHeaderSignature);
    Append16(overlay.memory, kZipVersion);
    Append16(overlay.memory, 0);  // flags
    Append16(overlay.memory, 0);  // stored
    Append16(overlay.memory, kDosTime);
    Append16(overlay.memory, kDosDate);
    Append32(overlay.memory, file.crc);
    Append32(overlay.memory, uint32_t(file.size));
    Append32(overlay.memory, uint32_t(file.size));
    Append16(overlay.memory, uint16_t(file.name.size()));
    Append16(overlay.memory, 0);
    overlay.memory.insert(overlay.memory.end(), file.name.begin(), file.name.end());
    add_memory(start);
    if (file.size) {
      overlay.segments.push_back({offset, file.size, int(i), 0});
      offset += file.size;
    }
  }

  // The central directory: the archive's own records, the replaced ones pointing at the mod file, then the new ones.
  const uint64_t central_offset = offset;
  const size_t central_start = overlay.memory.size();
  overlay.memory.insert(overlay.memory.end(), directory.central.begin(), directory.central.end());
  for (size_t i = 0; i < files.size(); ++i) {
    const ModFile& file = files[i];
    const auto it = std::find_if(directory.entries.begin(), directory.entries.end(),
                                 [&](const zip::CentralEntry& entry) { return zip::SameName(entry.name, file.name); });
    if (it != directory.entries.end()) {
      uint8_t* record = overlay.memory.data() + central_start + it->record_offset;
      Put16(record + 8, 0);
      Put16(record + 10, 0);
      Put32(record + 16, file.crc);
      Put32(record + 20, uint32_t(file.size));
      Put32(record + 24, uint32_t(file.size));
      Put32(record + 42, local_offsets[i]);
      ++overlay.replaced;
      continue;
    }
    Append32(overlay.memory, zip::kCentralHeaderSignature);
    Append16(overlay.memory, kZipVersion);  // made by
    Append16(overlay.memory, kZipVersion);  // needed
    Append16(overlay.memory, 0);            // flags
    Append16(overlay.memory, 0);            // stored
    Append16(overlay.memory, kDosTime);
    Append16(overlay.memory, kDosDate);
    Append32(overlay.memory, file.crc);
    Append32(overlay.memory, uint32_t(file.size));
    Append32(overlay.memory, uint32_t(file.size));
    Append16(overlay.memory, uint16_t(file.name.size()));
    Append16(overlay.memory, 0);  // extra
    Append16(overlay.memory, 0);  // comment
    Append16(overlay.memory, 0);  // disk
    Append16(overlay.memory, 0);  // internal attributes
    Append32(overlay.memory, 0);  // external attributes
    Append32(overlay.memory, local_offsets[i]);
    overlay.memory.insert(overlay.memory.end(), file.name.begin(), file.name.end());
    ++overlay.added;
  }
  const uint64_t central_size = overlay.memory.size() - central_start;
  const uint64_t entries = directory.entries.size() + overlay.added;
  if (central_offset + central_size + directory.end.size() > kLimit || entries > 0xFFFF) {
    return std::nullopt;
  }
  const size_t end_start = overlay.memory.size();
  overlay.memory.insert(overlay.memory.end(), directory.end.begin(), directory.end.end());
  uint8_t* end = overlay.memory.data() + end_start;
  Put16(end + 8, uint16_t(entries));
  Put16(end + 10, uint16_t(entries));
  Put32(end + 12, uint32_t(central_size));
  Put32(end + 16, uint32_t(central_offset));
  add_memory(central_start);

  overlay.total_size = offset;
  overlay.files = std::move(files);
  return overlay;
}

bool ReadOverlay(const Overlay& overlay, const zip::ReadAt& original, const ReadFile& file, uint64_t offset,
                 std::span<uint8_t> out) {
  if (offset > overlay.size() || out.size() > overlay.size() - offset) {
    return false;
  }
  if (offset < overlay.prefix_size) {
    const size_t head = size_t(std::min<uint64_t>(out.size(), overlay.prefix_size - offset));
    if (!original(offset, out.first(head))) {
      return false;
    }
    out = out.subspan(head);
    offset += head;
  }
  if (out.empty()) {
    return true;
  }
  auto segment = std::upper_bound(overlay.segments.begin(), overlay.segments.end(), offset,
                                  [](uint64_t value, const Segment& s) { return value < s.offset; });
  if (segment == overlay.segments.begin()) {
    return false;
  }
  --segment;
  for (; !out.empty(); ++segment) {
    if (segment == overlay.segments.end()) {
      return false;
    }
    const uint64_t within = offset - segment->offset;
    const size_t count = size_t(std::min<uint64_t>(out.size(), segment->size - within));
    if (segment->file < 0) {
      std::memcpy(out.data(), overlay.memory.data() + segment->memory_offset + within, count);
    } else if (!file(overlay.files[size_t(segment->file)], within, out.first(count))) {
      return false;
    }
    out = out.subspan(count);
    offset += count;
  }
  return true;
}

}  // namespace mua::mods
