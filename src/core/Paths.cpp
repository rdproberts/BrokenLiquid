#include "core/Paths.h"

#include <cstdlib>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <string>
#endif

namespace fs = std::filesystem;

namespace bl::paths {
namespace {

constexpr const char* kFolderName = "BrokenLiquid";

fs::path envPath(const char* name) {
#ifdef _WIN32
    const std::wstring wide(name, name + std::char_traits<char>::length(name)); // names are ASCII
    wchar_t* value = nullptr;
    size_t len = 0;
    if (_wdupenv_s(&value, &len, wide.c_str()) == 0 && value) {
        fs::path result(value);
        free(value);
        return result;
    }
    return {};
#else
    const char* value = std::getenv(name);
    return value && *value ? fs::path(value) : fs::path();
#endif
}

// A folder of the user's: an AppData folder on Windows, an XDG base folder elsewhere ($XDG_..., or its
// default under the home folder). Empty if there is none.
fs::path userFolder([[maybe_unused]] const char* windowsName, [[maybe_unused]] const char* xdgName,
                    [[maybe_unused]] const char* xdgDefault) {
#ifdef __APPLE__
    const char* const macDefault = "Library/Application Support";
#elif !defined(_WIN32)
    const char* const macDefault = nullptr;
#endif
#ifdef _WIN32
    return envPath(windowsName);
#else
    if (fs::path base = envPath(xdgName); base.is_absolute()) {
        return base; // a relative one is to be ignored (XDG Base Directory specification)
    }
    const fs::path home = envPath("HOME");
    return home.empty() ? fs::path() : home / (macDefault ? macDefault : xdgDefault);
#endif
}

fs::path portableRoot() { return executableDir() / "userdata"; }

} // namespace

fs::path executableDir() {
#ifdef _WIN32
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0) {
            return fs::current_path();
        }
        if (n < buffer.size()) {
            buffer.resize(n);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    return fs::path(buffer).parent_path();
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    std::error_code ec;
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        return fs::current_path();
    }
    const fs::path program = fs::canonical(buffer.c_str(), ec);
    return ec ? fs::current_path() : program.parent_path();
#else
    std::error_code ec;
    const fs::path program = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::current_path() : program.parent_path();
#endif
}

fs::path resourcesDir() {
    const fs::path programs = executableDir();
#ifdef __APPLE__
    if (programs.filename() == "MacOS" && programs.parent_path().filename() == "Contents") {
        return programs.parent_path() / "Resources";
    }
#endif
    return programs;
}

bool isPortable() {
    std::error_code ec;
    return fs::exists(executableDir() / "portable.flag", ec);
}

fs::path configDir() {
    if (isPortable()) {
        return portableRoot() / "config";
    }
    fs::path base = userFolder("APPDATA", "XDG_CONFIG_HOME", ".config");
    if (base.empty()) {
        base = fs::temp_directory_path();
    }
    return base / kFolderName;
}

fs::path localDataDir() {
    if (isPortable()) {
        return portableRoot() / "local";
    }
    fs::path base = userFolder("LOCALAPPDATA", "XDG_DATA_HOME", ".local/share");
    if (base.empty()) {
        base = fs::temp_directory_path();
    }
#ifdef __APPLE__
    if (envPath("XDG_DATA_HOME").empty()) {
        return base / kFolderName / "Local"; // the settings are in the folder above
    }
#endif
    return base / kFolderName;
}

fs::path logDir() { return localDataDir() / "logs"; }
fs::path crashDumpDir() { return localDataDir() / "crashdumps"; }
fs::path autosaveDir() { return localDataDir() / "autosave"; }
fs::path settingsFile() { return configDir() / "settings.json"; }

fs::path ensure(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

} // namespace bl::paths
