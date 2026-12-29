#include "core/SafeFile.h"

#include <system_error>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace bl::safefile {
namespace stdfs = std::filesystem;

#ifdef _WIN32
namespace {
constexpr int kBusyRetries = 10;
constexpr unsigned kBusyRetryMs = 100;
} // namespace
#endif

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
    if (backup.empty()) {
        stdfs::rename(with, file, ec); // over it
        error = ec ? ec.message() : std::string();
        return !ec;
    }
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
    // What opens the file for a moment (a virus scanner, the search indexer, Explorer making a
    // thumbnail) holds it only briefly: try again for a second before giving up.
    DWORD code = 0;
    for (int attempt = 0;; ++attempt) {
        if (ReplaceFileW(file.c_str(), with.c_str(), backup.empty() ? nullptr : backup.c_str(),
                         REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr, nullptr)) {
            return true;
        }
        code = GetLastError();
        if ((code != ERROR_SHARING_VIOLATION && code != ERROR_LOCK_VIOLATION) || attempt == kBusyRetries) {
            break;
        }
        Sleep(kBusyRetryMs);
    }
    if (code == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2 && !backup.empty() && !stdfs::exists(file, ec)) { // the old one is the backup now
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

namespace {

bool syncFile(const stdfs::path& file) {
#ifdef _WIN32
    int descriptor = -1;
    if (_wsopen_s(&descriptor, file.c_str(), _O_RDWR | _O_BINARY, _SH_DENYNO, 0) != 0) {
        return false;
    }
    const bool done = syncToDisk(descriptor);
    _close(descriptor);
#else
    const int descriptor = open(file.c_str(), O_RDWR);
    const bool done = syncToDisk(descriptor);
    if (descriptor >= 0) {
        close(descriptor);
    }
#endif
    return done;
}

// A new folder, which goes with everything in it.
struct Folder {
    stdfs::path path;
    ~Folder() {
        std::error_code ec;
        if (!path.empty()) {
            stdfs::remove_all(path, ec);
        }
    }
};

} // namespace

bool writeBeside(const stdfs::path& file, const std::function<bool(const stdfs::path&)>& write, std::string& error) {
    error.clear();
    Folder folder;
    std::error_code ec;
    for (int i = 0; folder.path.empty(); ++i) {
        stdfs::path path = file;
        path += i == 0 ? ".saving" : ".saving" + std::to_string(i);
        if (stdfs::create_directory(path, ec)) {
            folder.path = path;
        } else if ((ec && ec != std::errc::file_exists) || i == 1000) {
            error = ec ? ec.message() : "there is no name left for a folder beside it";
            return false;
        } // else it is somebody else's
    }
    if (!write(folder.path / file.filename())) {
        return false;
    }
    std::vector<stdfs::path> made;
    for (stdfs::directory_iterator it(folder.path, ec), end; !ec && it != end; it.increment(ec)) {
        made.push_back(it->path());
    }
    if (ec || made.empty()) {
        error = ec ? ec.message() : "nothing was written";
        return false;
    }
    for (const stdfs::path& one : made) {
        if (!syncFile(one)) {
            error = "the disk did not take it";
            return false;
        }
    }
    for (const stdfs::path& one : made) {
        if (!replaceFile(one, file.parent_path() / one.filename(), {}, error)) {
            return false;
        }
    }
    return true;
}

} // namespace bl::safefile
