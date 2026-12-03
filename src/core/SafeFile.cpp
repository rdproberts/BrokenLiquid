#include "core/SafeFile.h"

#include <system_error>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace bl::safefile {
namespace stdfs = std::filesystem;

bool syncToDisk(int descriptor) {
#ifdef _WIN32
    return descriptor >= 0 && _commit(descriptor) == 0;
#else
    return descriptor >= 0 && fsync(descriptor) == 0;
#endif
}

namespace {

// For file systems that cannot replace in one step: for a moment there is only the backup.
bool moveAside(const stdfs::path& with, const stdfs::path& file, const stdfs::path& backup, std::string& error) {
    std::error_code ec;
    stdfs::remove(backup, ec);
    stdfs::rename(file, backup, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    stdfs::rename(with, file, ec);
    if (ec) {
        error = ec.message();
        stdfs::rename(backup, file, ec); // the old version back
        return false;
    }
    return true;
}

} // namespace

bool replaceFile(const stdfs::path& with, const stdfs::path& file, const stdfs::path& backup, std::string& error) {
    std::error_code ec;
    if (!stdfs::exists(file, ec)) {
        stdfs::rename(with, file, ec);
        error = ec ? ec.message() : std::string();
        return !ec;
    }
#ifdef _WIN32
    if (ReplaceFileW(file.c_str(), with.c_str(), backup.c_str(), REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS,
                     nullptr, nullptr)) {
        return true;
    }
    const DWORD code = GetLastError();
    if (code == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2 && !stdfs::exists(file, ec)) { // the old one is the backup now
        stdfs::rename(with, file, ec);
        if (!ec) {
            return true;
        }
        stdfs::rename(backup, file, ec);
    }
    if (code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION || code == ERROR_ACCESS_DENIED) {
        error = std::system_category().message(static_cast<int>(code)); // moving it would not be allowed either
        return false;
    }
#endif
    return moveAside(with, file, backup, error);
}

} // namespace bl::safefile
