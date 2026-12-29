#include "core/Release.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>

#ifdef _WIN32
#include <windows.h>
#endif

namespace bl {

UpdateTarget nativeUpdateTarget() {
#ifdef _WIN32
#ifdef _M_ARM64
    return UpdateTarget::WindowsArm64;
#else
    // An x64 process can be running under emulation. Offer it the native installer.
    USHORT process = 0, machine = 0;
    if (IsWow64Process2(GetCurrentProcess(), &process, &machine) && machine == IMAGE_FILE_MACHINE_ARM64) {
        return UpdateTarget::WindowsArm64;
    }
    return UpdateTarget::WindowsX64;
#endif
#elif defined(__APPLE__)
    return UpdateTarget::MacArm64;
#elif defined(__aarch64__)
    return UpdateTarget::LinuxArm64;
#else
    return UpdateTarget::LinuxX64;
#endif
}

const char* installerName(UpdateTarget target) {
    switch (target) {
        case UpdateTarget::WindowsX64:
            return "BrokenLiquid-Setup.exe";
        case UpdateTarget::WindowsArm64:
            return "BrokenLiquid-arm64-Setup.exe";
        case UpdateTarget::LinuxX64:
            return "BrokenLiquid-x86_64.AppImage";
        case UpdateTarget::LinuxArm64:
            return "BrokenLiquid-aarch64.AppImage";
        case UpdateTarget::MacArm64:
            return "BrokenLiquid-arm64.dmg";
    }
    return "";
}

LinuxUpdate linuxUpdate(const std::filesystem::path& programDir, bool writableAppImage) {
    std::error_code error;
    if (std::filesystem::exists(programDir / "package-managed", error) || error) {
        return LinuxUpdate::PackageManager;
    }
    return writableAppImage ? LinuxUpdate::AppImage : LinuxUpdate::Manual;
}

namespace {

struct Version {
    std::array<int, 3> numbers{};
    std::string_view label; // "beta.2": before the version without one
};

std::optional<Version> parseVersion(std::string_view text) {
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) {
        text.remove_prefix(1);
    }
    Version v;
    if (const size_t build = text.find('+'); build != std::string_view::npos) {
        text = text.substr(0, build); // says nothing about the order
    }
    if (const size_t dash = text.find('-'); dash != std::string_view::npos) {
        v.label = text.substr(dash + 1);
        text = text.substr(0, dash);
        if (v.label.empty()) {
            return std::nullopt;
        }
    }
    for (size_t i = 0; i < v.numbers.size(); ++i) {
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), v.numbers[i]);
        if (error != std::errc() || end == text.data() || v.numbers[i] < 0) {
            return std::nullopt;
        }
        text.remove_prefix(static_cast<size_t>(end - text.data()));
        if (text.empty()) {
            return v;
        }
        if (text.front() != '.') {
            return std::nullopt;
        }
        text.remove_prefix(1);
    }
    return std::nullopt; // more than three numbers
}

// "beta.2" against "beta.10": part by part, numbers as numbers.
int compareLabels(std::string_view a, std::string_view b) {
    while (!a.empty() && !b.empty()) {
        const std::string_view x = a.substr(0, a.find('.')), y = b.substr(0, b.find('.'));
        int nx = 0, ny = 0;
        const auto rx = std::from_chars(x.data(), x.data() + x.size(), nx);
        const auto ry = std::from_chars(y.data(), y.data() + y.size(), ny);
        const bool numberX = !x.empty() && rx.ec == std::errc() && rx.ptr == x.data() + x.size();
        const bool numberY = !y.empty() && ry.ec == std::errc() && ry.ptr == y.data() + y.size();
        const int order = numberX && numberY ? nx - ny : numberX ? -1 : numberY ? 1 : x.compare(y);
        if (order != 0) {
            return order;
        }
        a.remove_prefix(std::min(a.size(), x.size() + 1));
        b.remove_prefix(std::min(b.size(), y.size() + 1));
    }
    return static_cast<int>(a.size()) - static_cast<int>(b.size());
}

} // namespace

bool isNewer(std::string_view version, std::string_view than) {
    const auto a = parseVersion(version), b = parseVersion(than);
    if (!a || !b) {
        return false;
    }
    if (a->numbers != b->numbers) {
        return a->numbers > b->numbers;
    }
    if (a->label.empty() || b->label.empty()) {
        return a->label.empty() && !b->label.empty();
    }
    return compareLabels(a->label, b->label) > 0;
}

std::optional<Release> parseRelease(std::string_view json, std::string_view downloads, UpdateTarget target) {
    const nlohmann::json j = nlohmann::json::parse(json, nullptr, false);
    if (!j.is_object()) {
        return std::nullopt;
    }
    const auto text = [&j](const char* key) {
        const auto it = j.find(key);
        return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    const auto flag = [&j](const char* key) {
        const auto it = j.find(key);
        return it != j.end() && it->is_boolean() && it->get<bool>();
    };
    Release r{text("tag_name"), text("html_url"), text("body")};
    if (flag("draft") || !parseVersion(r.version) || !r.page.starts_with(kReleasePages)) {
        return std::nullopt;
    }
    if (r.version.front() == 'v' || r.version.front() == 'V') {
        r.version.erase(0, 1);
    }
    if (const auto assets = j.find("assets"); assets != j.end() && assets->is_array() && !downloads.empty()) {
        for (const nlohmann::json& asset : *assets) {
            if (!asset.is_object() || asset.value("name", nlohmann::json()) != installerName(target)) {
                continue;
            }
            const nlohmann::json url = asset.value("browser_download_url", nlohmann::json());
            const nlohmann::json digest = asset.value("digest", nlohmann::json());
            const nlohmann::json size = asset.value("size", nlohmann::json());
            if (!url.is_string() || !digest.is_string() || !size.is_number_unsigned()) {
                continue;
            }
            const std::string address = url.get<std::string>();
            std::string sha = digest.get<std::string>();
            if (!address.starts_with(downloads) || !sha.starts_with("sha256:") || size.get<std::uint64_t>() == 0) {
                continue;
            }
            sha.erase(0, 7);
            std::transform(sha.begin(), sha.end(), sha.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (sha.size() != 64 || sha.find_first_not_of("0123456789abcdef") != std::string::npos) {
                continue;
            }
            r.installer = address;
            r.installerSha256 = sha;
            r.installerSize = size.get<std::uint64_t>();
        }
    }
    return r;
}

} // namespace bl
