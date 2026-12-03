// Mods folder: the archive served to the game holds the mod files as replaced and added entries, reads back as a
// valid ZIP with the original entries intact, and the files are split over the game's archives by name.
// Run: mua_mod_overlay_tests

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

#include "mod_overlay.h"
#include "updater/third_party/miniz/miniz.h"

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

using Bytes = std::vector<uint8_t>;

Bytes Text(const char* text) {
  return Bytes(text, text + std::strlen(text));
}

// A ZIP as the games ship them: deflated and stored entries, and four bytes after the end record.
Bytes MakeZip(const std::vector<std::pair<std::string, Bytes>>& entries) {
  mz_zip_archive zip{};
  mz_zip_writer_init_heap(&zip, 0, 0);
  int index = 0;
  for (const auto& [name, data] : entries) {
    mz_zip_writer_add_mem(&zip, name.c_str(), data.data(), data.size(), (index++ % 2) ? MZ_NO_COMPRESSION : MZ_BEST_SPEED);
  }
  void* buffer = nullptr;
  size_t size = 0;
  mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size);
  Bytes out(static_cast<uint8_t*>(buffer), static_cast<uint8_t*>(buffer) + size);
  mz_zip_writer_end(&zip);
  mz_free(buffer);
  for (uint8_t b : {0x50, 0x4b, 0x05, 0x06}) {
    out.push_back(b);
  }
  return out;
}

mua::zip::ReadAt Reader(const Bytes& bytes) {
  return [&bytes](uint64_t offset, std::span<uint8_t> out) {
    if (offset > bytes.size() || out.size() > bytes.size() - offset) {
      return false;
    }
    std::memcpy(out.data(), bytes.data() + offset, out.size());
    return true;
  };
}

mua::mods::ModFile Mod(const char* name, const Bytes& data) {
  mua::mods::ModFile file;
  file.name = name;
  file.size = data.size();
  file.crc = mua::mods::Crc32Update(mua::mods::kCrc32Init, data);
  return file;
}

void TestNames() {
  std::printf("entry names and what counts as a game file\n");
  CHECK(mua::mods::EntryName("Actors\\17001.IGB") == "actors/17001.igb");
  CHECK(mua::mods::EntryName("/data/herostat.engb") == "data/herostat.engb");
  for (const char* name : {"actors/17001.igb", "data/herostat.engb", "scripts/menus/start.py", "sounds/eng/h/u/hulk_m.zsm"}) {
    CHECK(mua::mods::IsModFile(name));
  }
  // Notes at the top of the folder, hidden files and the sources mods keep beside the game's files.
  for (const char* name : {"readme.igb", "", "actors/.gitignore", "data/herostat.engb.xml", "sounds/eng/h/u/hulk_m.json",
                           "docs/install.txt", "actors/"}) {
    CHECK(!mua::mods::IsModFile(name));
  }
}

void TestFilesFor() {
  std::printf("a file goes to the archives that have its name, or counts as new\n");
  const std::vector<mua::mods::ModFile> files = {Mod("actors/17001.igb", {}), Mod("data/herostat.engb", {}),
                                                 Mod("actors/14802.igb", {})};
  const std::vector<std::string_view> dlc = {"Actors\\17001.igb", "data/herostat.engb"};
  const std::vector<std::string_view> update = {"data/HEROSTAT.engb"};
  CHECK(mua::mods::FilesFor(files, dlc, false).size() == 2);
  CHECK(mua::mods::FilesFor(files, update, false).size() == 1);
  CHECK(mua::mods::FilesFor(files, update, false)[0].name == "data/herostat.engb");
  const auto fresh = mua::mods::FilesFor(files, dlc, true);
  CHECK(fresh.size() == 1 && fresh[0].name == "actors/14802.igb");
}

void TestOverlay() {
  std::printf("the served archive is a valid ZIP with the mod files in place\n");
  const Bytes kept = Text("kept as the game ships it, kept as the game ships it");
  const Bytes original = Text("the game's own model");
  const Bytes zip = MakeZip({{"data/kept.xmlb", kept}, {"actors/17001.igb", original}, {"ui/menu.igb", kept}});
  const auto directory = mua::zip::ReadDirectory(Reader(zip), zip.size());
  CHECK(directory.has_value());
  if (!directory) {
    return;
  }
  std::map<std::string, Bytes> disk = {{"actors/17001.igb", Text("a replacement model, longer than the original one")},
                                       {"actors/14802.igb", Text("a new character")},
                                       {"data/empty.xmlb", {}}};
  std::vector<mua::mods::ModFile> files;
  for (const auto& [name, data] : disk) {
    files.push_back(Mod(name.c_str(), data));
  }
  const auto overlay = mua::mods::BuildOverlay(*directory, files);
  CHECK(overlay.has_value());
  if (!overlay) {
    return;
  }
  CHECK(overlay->replaced == 1 && overlay->added == 2);
  CHECK(overlay->prefix_size == directory->central_offset);

  size_t file_reads = 0;
  const mua::mods::ReadFile read_file = [&](const mua::mods::ModFile& file, uint64_t offset, std::span<uint8_t> out) {
    ++file_reads;
    const Bytes& data = disk.at(file.name);
    if (offset > data.size() || out.size() > data.size() - offset) {
      return false;
    }
    std::memcpy(out.data(), data.data() + offset, out.size());
    return true;
  };
  Bytes served(overlay->size());
  CHECK(mua::mods::ReadOverlay(*overlay, Reader(zip), read_file, 0, served));
  CHECK(file_reads == 2);  // the empty file has no bytes to read

  // Any window gives the same bytes as the whole, including ones that span the original, a header and a file.
  for (uint64_t start : {uint64_t(0), overlay->prefix_size - 3, overlay->prefix_size + 5, overlay->size() - 9}) {
    for (size_t count : {size_t(1), size_t(9), size_t(70)}) {
      if (start + count > served.size()) {
        continue;
      }
      Bytes window(count);
      CHECK(mua::mods::ReadOverlay(*overlay, Reader(zip), read_file, start, window));
      CHECK(std::memcmp(window.data(), served.data() + start, count) == 0);
    }
  }
  Bytes past(4);
  CHECK(!mua::mods::ReadOverlay(*overlay, Reader(zip), read_file, overlay->size() - 2, past));

  // The port's own reader, which checks what the title's reader checks, finds every entry with the right bytes.
  const auto result = mua::zip::ReadDirectory(Reader(served), served.size());
  CHECK(result.has_value());
  if (!result) {
    return;
  }
  CHECK(result->entries.size() == 5);
  const auto bytes_of = [&](const char* name) {
    const mua::zip::CentralEntry* entry = mua::zip::Find(*result, name);
    return entry ? mua::zip::ReadEntry(Reader(served), *entry) : std::nullopt;
  };
  CHECK(bytes_of("data/kept.xmlb") == kept);
  CHECK(bytes_of("ui/menu.igb") == kept);
  CHECK(bytes_of("ACTORS\\17001.igb") == disk["actors/17001.igb"]);
  CHECK(bytes_of("actors/14802.igb") == disk["actors/14802.igb"]);
  CHECK(bytes_of("data/empty.xmlb") == Bytes{});
  // The four bytes after the end record are still there.
  CHECK(served.size() >= 4 && std::memcmp(served.data() + served.size() - 4, zip.data() + zip.size() - 4, 4) == 0);

  // miniz reads it too.
  mz_zip_archive reader{};
  CHECK(mz_zip_reader_init_mem(&reader, served.data(), served.size() - 4, 0));
  CHECK(mz_zip_reader_get_num_files(&reader) == 5);
  CHECK(mz_zip_validate_archive(&reader, 0));
  mz_zip_reader_end(&reader);
}

void TestRefusals() {
  std::printf("two files with one name are refused\n");
  const Bytes zip = MakeZip({{"data/kept.xmlb", Text("x")}});
  const auto directory = mua::zip::ReadDirectory(Reader(zip), zip.size());
  CHECK(directory.has_value());
  if (!directory) {
    return;
  }
  CHECK(!mua::mods::BuildOverlay(*directory, {Mod("actors/a.igb", {}), Mod("actors/A.igb", {})}).has_value());
  const auto none = mua::mods::BuildOverlay(*directory, {});
  CHECK(none.has_value() && none->size() == zip.size() && none->added == 0 && none->replaced == 0);
}

}  // namespace

int main() {
  TestNames();
  TestFilesFor();
  TestOverlay();
  TestRefusals();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
