// What the update check makes of the release feed, and what a crash leaves for the next start.

#include "core/CrashHandler.h"
#include "core/Release.h"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <sstream>

using namespace bl;
namespace fs = std::filesystem;

TEST(Release, VersionsAreComparedAsNumbers) {
    EXPECT_TRUE(isNewer("1.10.0", "1.9.9"));
    EXPECT_TRUE(isNewer("v1.0.1", "1.0.0"));
    EXPECT_TRUE(isNewer("1.1", "1.0.9"));
    EXPECT_TRUE(isNewer("1.0.0", "1.0.0-beta.2"));
    EXPECT_TRUE(isNewer("1.0.0-beta.10", "1.0.0-beta.2"));
    EXPECT_TRUE(isNewer("1.0.0-rc.1", "1.0.0-beta.2"));
    EXPECT_FALSE(isNewer("1.0.0", "1.0.0"));
    EXPECT_FALSE(isNewer("1.0.0+abc", "1.0.0"));
    EXPECT_FALSE(isNewer("0.9.0", "1.0.0"));
    EXPECT_FALSE(isNewer("1.0.0-beta.2", "1.0.0"));
    for (const char* no : {"", "v", "next", "1.2.3.4", "1..2", "1.2.", "-1.0.0", "99999999999999999999.0.0", "2.0.0-"}) {
        EXPECT_FALSE(isNewer(no, "1.0.0")) << no;
        EXPECT_FALSE(isNewer("1.0.0", no)) << no;
    }
}

TEST(Release, ReadsTheFeed) {
    const std::string page = std::string(kReleasePages) + "releases/tag/v1.2.0";
    const auto r = parseRelease(R"({"tag_name": "v1.2.0", "html_url": ")" + page + R"(", "body": "- New", "draft": false})");
    ASSERT_TRUE(r);
    EXPECT_EQ(r->version, "1.2.0");
    EXPECT_EQ(r->page, page);
    EXPECT_EQ(r->notes, "- New");

    EXPECT_FALSE(parseRelease(""));
    EXPECT_FALSE(parseRelease("<html>"));
    EXPECT_FALSE(parseRelease("[]"));
    EXPECT_FALSE(parseRelease(R"({"message": "Not Found"})"));
    EXPECT_FALSE(parseRelease(R"({"tag_name": 3, "html_url": ")" + page + "\"}"));
    EXPECT_FALSE(parseRelease(R"({"tag_name": "v1.2.0", "html_url": ")" + page + R"(", "draft": true})"));
    // Nobody is sent anywhere else.
    EXPECT_FALSE(parseRelease(R"({"tag_name": "v1.2.0", "html_url": "https://example.com/setup.exe"})"));
    EXPECT_FALSE(parseRelease(R"({"tag_name": "v1.2.0", "html_url": "file:///c:/windows/system32/cmd.exe"})"));
}

TEST(Crash, ReportsAreShownOnceWithTheLog) {
    const fs::path dir = fs::temp_directory_path() / "bl_test_crash";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path log = dir / "bl.log";
    {
        std::ofstream out(log);
        for (int i = 0; i < 500; ++i) {
            out << "line " << i << '\n';
        }
    }
    EXPECT_TRUE(crash::newReports(dir, log).empty());
    EXPECT_TRUE(crash::newReports(dir / "nowhere", log).empty());
    const auto now = fs::file_time_type::clock::now();
    for (int i = 10; i < 24; ++i) {
        const fs::path dump = dir / ("BrokenLiquid-202601" + std::to_string(i) + "-120000.dmp");
        std::ofstream(dump) << "dump";
        fs::last_write_time(dump, now - std::chrono::hours(24 - i));
    }
    const std::vector<fs::path> found = crash::newReports(dir, log);
    ASSERT_EQ(found.size(), 10u); // the rest is gone
    EXPECT_EQ(found.back().filename(), "BrokenLiquid-20260123-120000.dmp");
    EXPECT_FALSE(fs::exists(dir / "BrokenLiquid-20260110-120000.dmp"));
    std::stringstream text;
    text << std::ifstream(fs::path(found.back()).replace_extension(".txt")).rdbuf();
    EXPECT_NE(text.str().find("line 499"), std::string::npos);
    EXPECT_EQ(text.str().find("line 299\n"), std::string::npos);

    crash::markSeen(dir);
    EXPECT_TRUE(crash::newReports(dir, log).empty());
    const fs::path later = dir / "BrokenLiquid-20260201-120000.dmp";
    std::ofstream(later) << "dump";
    fs::last_write_time(later, now + std::chrono::hours(1));
    EXPECT_EQ(crash::newReports(dir, log), std::vector<fs::path>{later});
    fs::remove_all(dir);
}
