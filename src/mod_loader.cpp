#include "mod_loader.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <system_error>
#include <vector>

#include <rex/filesystem.h>
#include <rex/filesystem/entry.h>
#include <rex/filesystem/file.h>
#include <rex/filesystem/vfs.h>
#include <rex/logging.h>

#include "mod_overlay.h"
#include "path_utf8.h"

namespace mua::mods {
namespace {

using rex::X_STATUS;
using rex::filesystem::Entry;
using rex::filesystem::File;
using rex::filesystem::FileAccess;

constexpr uint32_t kWriteAccess = FileAccess::kGenericWrite | FileAccess::kFileWriteData | FileAccess::kFileAppendData;
constexpr uint32_t kReadAccess = FileAccess::kGenericRead | FileAccess::kFileReadData;

constexpr char kGoldFolder[] = "mua1-gold";
// The game's archives. A mod file takes the place of the game's file in every archive that has one.
constexpr const char* kGoldArchives[] = {"game:\\muadlc_content.zip", "game:\\muadlc_titleupdate.zip",
                                         "game:\\z\\assetsfb.zip"};
constexpr size_t kNewFilesArchive = 0;

// The overlay with the one mod file it last read from kept open: the game reads an entry front to back.
class LoadedMods {
 public:
  explicit LoadedMods(Overlay overlay) : overlay_(std::move(overlay)) {}

  const Overlay& overlay() const { return overlay_; }

  bool ReadFile(const ModFile& file, uint64_t offset, std::span<uint8_t> out) {
    std::lock_guard lock(mutex_);
    if (open_ != &file) {
      stream_.close();
      stream_.clear();
      stream_.open(file.path, std::ios::binary);
      open_ = stream_ ? &file : nullptr;
    }
    if (!open_) {
      return false;
    }
    stream_.clear();
    stream_.seekg(std::streamoff(offset));
    stream_.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size()));
    return size_t(stream_.gcount()) == out.size();
  }

 private:
  Overlay overlay_;
  std::mutex mutex_;
  std::ifstream stream_;
  const ModFile* open_ = nullptr;
};

struct ChildrenAccess : Entry {
  static std::vector<std::unique_ptr<Entry>> Entry::*Member() { return &ChildrenAccess::children_; }
};

class ModsFile final : public File {
 public:
  ModsFile(uint32_t file_access, Entry* entry, File* original, std::shared_ptr<LoadedMods> mods)
      : File(file_access, entry), original_(original), mods_(std::move(mods)) {}
  ~ModsFile() override { original_->Destroy(); }

  void Destroy() override { delete this; }

  X_STATUS ReadSync(std::span<uint8_t> buffer, size_t byte_offset, size_t* out_bytes_read) override {
    *out_bytes_read = 0;
    if (!(file_access_ & kReadAccess)) {
      return X_STATUS_ACCESS_DENIED;
    }
    const uint64_t size = mods_->overlay().size();
    const size_t count = byte_offset >= size ? 0 : size_t(std::min<uint64_t>(buffer.size(), size - byte_offset));
    const zip::ReadAt original = [this](uint64_t offset, std::span<uint8_t> out) {
      size_t read = 0;
      return original_->ReadSync(out, size_t(offset), &read) == X_STATUS_SUCCESS && read == out.size();
    };
    const ReadFile file = [this](const ModFile& mod, uint64_t offset, std::span<uint8_t> out) {
      return mods_->ReadFile(mod, offset, out);
    };
    if (!ReadOverlay(mods_->overlay(), original, file, byte_offset, buffer.first(count))) {
      return X_STATUS_END_OF_FILE;
    }
    *out_bytes_read = count;
    return X_STATUS_SUCCESS;
  }

  X_STATUS WriteSync(std::span<const uint8_t>, size_t, size_t* out_bytes_written) override {
    *out_bytes_written = 0;
    return X_STATUS_ACCESS_DENIED;
  }

 private:
  File* original_;
  std::shared_ptr<LoadedMods> mods_;
};

class ModsEntry final : public Entry {
 public:
  ModsEntry(std::unique_ptr<Entry> original, std::shared_ptr<LoadedMods> mods)
      : Entry(original->device(), original->parent(), original->path()),
        original_(std::move(original)),
        mods_(std::move(mods)) {
    attributes_ = original_->attributes();
    size_ = size_t(mods_->overlay().size());
    allocation_size_ = size_;
    create_timestamp_ = original_->create_timestamp();
    access_timestamp_ = original_->access_timestamp();
    write_timestamp_ = original_->write_timestamp();
  }

  X_STATUS Open(uint32_t desired_access, File** out_file) override {
    if (desired_access & kWriteAccess) {
      return X_STATUS_ACCESS_DENIED;
    }
    File* original = nullptr;
    const X_STATUS status = original_->Open(desired_access, &original);
    if (XFAILED(status)) {
      return status;
    }
    *out_file = new ModsFile(desired_access, this, original, mods_);
    return X_STATUS_SUCCESS;
  }

 private:
  std::unique_ptr<Entry> original_;
  std::shared_ptr<LoadedMods> mods_;
};

bool FileCrc(const std::filesystem::path& path, uint64_t size, uint32_t& crc) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  std::vector<uint8_t> buffer(1 << 20);
  crc = kCrc32Init;
  uint64_t done = 0;
  while (done < size) {
    const size_t want = size_t(std::min<uint64_t>(buffer.size(), size - done));
    in.read(reinterpret_cast<char*>(buffer.data()), std::streamsize(want));
    if (size_t(in.gcount()) != want) {
      return false;
    }
    crc = Crc32Update(crc, std::span<const uint8_t>(buffer.data(), want));
    done += want;
  }
  return true;
}

std::vector<ModFile> CollectFiles(const std::filesystem::path& folder, size_t& skipped) {
  std::vector<ModFile> files;
  std::error_code ec;
  for (std::filesystem::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code file_ec;
    if (!it->is_regular_file(file_ec)) {
      continue;
    }
    ModFile file;
    file.name = EntryName(Utf8(std::filesystem::relative(it->path(), folder, file_ec)));
    file.path = it->path();
    file.size = it->file_size(file_ec);
    if (file_ec || !IsModFile(file.name) || !FileCrc(file.path, file.size, file.crc)) {
      ++skipped;
      continue;
    }
    files.push_back(std::move(file));
  }
  return files;
}



// Swaps the archive's entry for one that serves it with `files`. False when the archive cannot take them.
bool OverlayArchive(rex::filesystem::VirtualFileSystem* vfs, const char* archive, const zip::Directory& directory,
                    std::vector<ModFile> files, size_t& replaced, size_t& added) {
  Entry* entry = vfs->ResolvePath(archive);
  auto overlay = BuildOverlay(directory, std::move(files));
  if (!entry || !entry->parent() || !overlay) {
    REXLOG_WARN("Mods: the files for {} do not fit it (4 GiB, 65535 entries); they are not loaded", archive);
    return false;
  }
  auto& siblings = entry->parent()->*ChildrenAccess::Member();
  const auto slot =
      std::find_if(siblings.begin(), siblings.end(), [&](const std::unique_ptr<Entry>& e) { return e.get() == entry; });
  if (slot == siblings.end()) {
    REXLOG_WARN("Mods: {} is not in its folder's entries; its files are not loaded", archive);
    return false;
  }
  replaced += overlay->replaced;
  added += overlay->added;
  auto mods = std::make_shared<LoadedMods>(std::move(*overlay));
  *slot = std::make_unique<ModsEntry>(std::move(*slot), std::move(mods));
  return true;
}

std::optional<zip::Directory> ReadArchiveDirectory(rex::filesystem::VirtualFileSystem* vfs, const char* archive) {
  Entry* entry = vfs->ResolvePath(archive);
  File* file = nullptr;
  if (!entry || !entry->parent() || XFAILED(entry->Open(FileAccess::kGenericRead, &file)) || !file) {
    return std::nullopt;
  }
  const zip::ReadAt read = [file](uint64_t offset, std::span<uint8_t> out) {
    size_t got = 0;
    return file->ReadSync(out, size_t(offset), &got) == X_STATUS_SUCCESS && got == out.size();
  };
  auto directory = zip::ReadDirectory(read, entry->size());
  file->Destroy();
  return directory;
}

}  // namespace

bool InstallMods(rex::filesystem::VirtualFileSystem* vfs, GameId game, const std::filesystem::path& port_folder) {
  if (game != GameId::kMua1Gold || !vfs) {
    return false;
  }
  const std::filesystem::path folder = port_folder / kModsFolder / kGoldFolder;
  std::error_code ec;
  if (!std::filesystem::is_directory(folder, ec)) {
    REXLOG_INFO("Mods: none (no {}\\{} folder)", kModsFolder, kGoldFolder);
    return false;
  }
  const auto start = std::chrono::steady_clock::now();
  size_t skipped = 0;
  const std::vector<ModFile> files = CollectFiles(folder, skipped);
  if (files.empty()) {
    REXLOG_INFO("Mods: none ({}\\{} holds no game files)", kModsFolder, kGoldFolder);
    return false;
  }

  std::vector<zip::Directory> directories;
  for (const char* archive : kGoldArchives) {
    auto directory = ReadArchiveDirectory(vfs, archive);
    if (!directory) {
      REXLOG_WARN("Mods: {} could not be read; mods are not loaded", archive);
      return false;
    }
    directories.push_back(std::move(*directory));
  }
  std::vector<std::vector<ModFile>> placed;
  for (const zip::Directory& directory : directories) {
    std::vector<std::string_view> names;
    for (const zip::CentralEntry& entry : directory.entries) {
      names.push_back(entry.name);
    }
    placed.push_back(FilesFor(files, names, false));
  }
  // A file no archive has goes where the game's own added characters are.
  std::vector<std::string_view> every_name;
  for (const zip::Directory& directory : directories) {
    for (const zip::CentralEntry& entry : directory.entries) {
      every_name.push_back(entry.name);
    }
  }
  for (ModFile& file : FilesFor(files, every_name, true)) {
    placed[kNewFilesArchive].push_back(std::move(file));
  }

  uint64_t bytes = 0;
  for (const ModFile& mod : files) {
    bytes += mod.size;
  }
  size_t replaced = 0;
  size_t added = 0;
  bool any = false;
  for (size_t i = 0; i < directories.size(); ++i) {
    if (!placed[i].empty()) {
      any |= OverlayArchive(vfs, kGoldArchives[i], directories[i], std::move(placed[i]), replaced, added);
    }
  }
  const auto elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  REXLOG_INFO("Mods: {} file(s) from {}\\{} | {} new, {} replacing the game's | {:.1f} MB | {} skipped | {} ms",
              files.size(), kModsFolder, kGoldFolder, added, replaced, double(bytes) / (1024.0 * 1024.0), skipped,
              elapsed);
  return any;
}

}  // namespace mua::mods