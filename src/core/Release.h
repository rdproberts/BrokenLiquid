#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace bl {

// A published version, as the update check reads it from the public release feed (PLAN.md 10.5).
struct Release {
    std::string version; // "1.2.3"
    std::string page;    // where to get it
    std::string notes;   // Markdown
    // The installer, when the release has one whose SHA-256 GitHub gives: an update installs itself
    // (Help > Check for Updates). Empty otherwise.
    std::string installer;       // URL
    std::string installerSha256; // lower-case hex
    std::uint64_t installerSize = 0;
};

// Where the feed is: a plain GET without anything about this PC or user in it.
inline constexpr const char* kReleaseFeed = "https://api.github.com/repos/rdproberts/BrokenLiquid/releases/latest";
// Every page a release may lead to begins with this.
inline constexpr const char* kReleasePages = "https://github.com/rdproberts/BrokenLiquid/";
// And every installer it may download (`downloads` of parseRelease).
inline constexpr const char* kReleaseDownloads = "https://github.com/rdproberts/BrokenLiquid/releases/download/";

enum class UpdateTarget { WindowsX64, WindowsArm64, LinuxX64, LinuxArm64, MacArm64 };
UpdateTarget nativeUpdateTarget();
const char* installerName(UpdateTarget target);
inline const char* const kInstallerName = installerName(nativeUpdateTarget());

// A managed installation takes precedence even if a launcher passed on its own APPIMAGE.
enum class LinuxUpdate { PackageManager, AppImage, Manual };
LinuxUpdate linuxUpdate(const std::filesystem::path& programDir, bool writableAppImage);

// Nothing if it is no release: not JSON, a draft, without a version, or its page is somewhere else.
// An installer whose address does not begin with `downloads` is left out.
std::optional<Release> parseRelease(std::string_view json, std::string_view downloads = kReleaseDownloads,
                                    UpdateTarget target = nativeUpdateTarget());

// Compares versions such as "1.2.3", "v1.10" or "1.0.0-beta.2" (older than 1.0.0). False if either is
// no version.
bool isNewer(std::string_view version, std::string_view than);

} // namespace bl
