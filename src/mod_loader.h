#pragma once

#include <filesystem>

#include "game_definition.h"

namespace rex::filesystem {
class VirtualFileSystem;
}

namespace mua::mods {

// Serves the files of <port folder>\mods\mua1-gold\ to the game as entries of its own archives, which stay as they
// are on disk. A file with the path of a game file takes that file's place in every archive that has it (the DLC
// archive, the title update, z\assetsfb.zip); any other file is added to the DLC archive, where the game finds the
// characters it added itself. Must run before the title opens its archives. False when no mod is loaded.
//
// Gold Edition only. The files must be in the Xbox 360 game's formats: a model built for the 2006 PC game
// (igGeometryAttr1_5 geometry) stops the game when it is loaded, and PC sounds (ZSNDPC) are not the console's
// (ZSNDXENO).
bool InstallMods(rex::filesystem::VirtualFileSystem* vfs, GameId game, const std::filesystem::path& port_folder);

}  // namespace mua::mods
