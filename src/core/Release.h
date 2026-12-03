#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace bl {

// A published version, as the update check reads it from the public release feed (PLAN.md 10.5).
struct Release {
    std::string version; // "1.2.3"
    std::string page;    // where to get it
    std::string notes;   // Markdown
};

// Where the feed is: a plain GET without anything about this PC or user in it.
inline constexpr const char* kReleaseFeed = "https://api.github.com/repos/rdproberts/BrokenLiquid/releases/latest";
// Every page a release may lead to begins with this.
inline constexpr const char* kReleasePages = "https://github.com/rdproberts/BrokenLiquid/";

// Nothing if it is no release: not JSON, a draft, without a version, or its page is somewhere else.
std::optional<Release> parseRelease(std::string_view json);

// Compares versions such as "1.2.3", "v1.10" or "1.0.0-beta.2" (older than 1.0.0). False if either is
// no version.
bool isNewer(std::string_view version, std::string_view than);

} // namespace bl
