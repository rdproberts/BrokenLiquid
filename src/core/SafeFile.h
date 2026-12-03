#pragma once

#include <filesystem>
#include <string>

// What saving a file takes so that a power cut or a full disk cannot lose both versions of it.
namespace bl::safefile {

// Waits until what was written to the open file is on the disk. `descriptor`: the C runtime's.
bool syncToDisk(int descriptor);

// Puts `with` in the place of `file`, which becomes `backup` (an older backup goes), in one step
// where the file system can. If `file` is not there, `with` is just moved. On failure both are as
// they were, and `error` says why.
bool replaceFile(const std::filesystem::path& with, const std::filesystem::path& file, const std::filesystem::path& backup,
                 std::string& error);

} // namespace bl::safefile
