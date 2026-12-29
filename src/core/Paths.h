#pragma once

#include <filesystem>

namespace bl::paths {

// Where BrokenLiquid keeps its files. Normal installs follow the Windows conventions from the plan:
//   config  -> %APPDATA%\BrokenLiquid        (settings.json, keymap, plugins)
//   local   -> %LOCALAPPDATA%\BrokenLiquid   (logs, autosave, crash dumps, caches)
// On a Mac ~/Library/Application Support/BrokenLiquid, with the local files in Local there. Elsewhere,
// and on a Mac where they are set, the XDG folders: ~/.config/BrokenLiquid and ~/.local/share/BrokenLiquid.
// Portable mode (a file named "portable.flag" next to the executable) keeps everything in
// <exe dir>\userdata instead.

std::filesystem::path executableDir();
// Where what comes with the programs is (Python's library): beside them, or in a Mac's app bundle in its
// Resources folder.
std::filesystem::path resourcesDir();
bool isPortable();

std::filesystem::path configDir();
std::filesystem::path localDataDir();
std::filesystem::path logDir();
std::filesystem::path crashDumpDir();
std::filesystem::path autosaveDir();
std::filesystem::path settingsFile();

// Creates the directory (and parents) if needed and returns it.
std::filesystem::path ensure(const std::filesystem::path& dir);

} // namespace bl::paths
