// What the update check makes of the release feed, and what a crash leaves for the next start.

#include "core/CrashHandler.h"
#include "core/Release.h"

#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <sstream>

using namespace bl;
namespace fs = std::filesystem;

TEST(Release, ManagedPackagesNeverReplaceAnAppImage) {
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const fs::path dir = folder.path().toStdWString();
    EXPECT_EQ(linuxUpdate(dir, false), LinuxUpdate::Manual);
    EXPECT_EQ(linuxUpdate(dir, true), LinuxUpdate::AppImage);
    ASSERT_TRUE(std::ofstream(dir / "package-managed").good());
    EXPECT_EQ(linuxUpdate(dir, false), LinuxUpdate::PackageManager);
    EXPECT_EQ(linuxUpdate(dir, true), LinuxUpdate::PackageManager);
    EXPECT_TRUE(isNewer("1.2.3", "1.2.2"));
}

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
    EXPECT_TRUE(r->installer.empty());
}

// The installer comes with its SHA-256 from GitHub, from the release's own downloads, or not at all.
TEST(Release, FindsTheInstaller) {
    const std::string page = std::string(kReleasePages) + "releases/tag/v1.2.0";
    const std::string url = std::string(kReleaseDownloads) + "v1.2.0/BrokenLiquid-Setup.exe";
    const std::string sha = "0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef";
    const auto withAsset = [&](const std::string& asset) {
        return parseRelease(R"({"tag_name": "v1.2.0", "html_url": ")" + page + R"(", "assets": [)" + asset + "]}");
    };
    const auto asset = [&](const std::string& name, const std::string& address, const std::string& digest, const std::string& size) {
        return R"({"name": ")" + name + R"(", "browser_download_url": ")" + address + R"(", "digest": ")" + digest +
               R"(", "size": )" + size + "}";
    };
    const auto r = withAsset(asset("BrokenLiquid-1.2.0-portable.zip", url, "sha256:" + sha, "5") + "," +
                             asset(kInstallerName, url, "sha256:" + sha, "123456"));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->installer, url);
    EXPECT_EQ(r->installerSha256, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    EXPECT_EQ(r->installerSize, 123456u);

    EXPECT_TRUE(withAsset(asset(kInstallerName, "https://example.com/BrokenLiquid-Setup.exe", "sha256:" + sha, "1"))->installer.empty());
    EXPECT_TRUE(withAsset(asset(kInstallerName, url, "md5:" + sha.substr(0, 32), "1"))->installer.empty());
    EXPECT_TRUE(withAsset(asset(kInstallerName, url, "sha256:" + sha.substr(1), "1"))->installer.empty());
    EXPECT_TRUE(withAsset(asset(kInstallerName, url, "sha256:" + sha, "0"))->installer.empty());
    EXPECT_TRUE(withAsset(asset(kInstallerName, url, "sha256:" + sha, "-1"))->installer.empty());
    EXPECT_TRUE(withAsset(R"({"name": "BrokenLiquid-Setup.exe"})")->installer.empty());
    // A test feed names where its installers are.
    const auto local = parseRelease(R"({"tag_name": "v1.2.0", "html_url": ")" + page + R"(", "assets": [)" +
                                        asset(kInstallerName, "file:///E:/feed/BrokenLiquid-Setup.exe", "sha256:" + sha, "9") + "]}",
                                    "file:///E:/feed/");
    ASSERT_TRUE(local);
    EXPECT_EQ(local->installer, "file:///E:/feed/BrokenLiquid-Setup.exe");
}

TEST(Release, SelectsOnlyTheNativeInstaller) {
    const std::pair<UpdateTarget, std::string> installers[] = {
        {UpdateTarget::WindowsX64, "BrokenLiquid-Setup.exe"},
        {UpdateTarget::WindowsArm64, "BrokenLiquid-arm64-Setup.exe"},
        {UpdateTarget::LinuxX64, "BrokenLiquid-x86_64.AppImage"},
        {UpdateTarget::LinuxArm64, "BrokenLiquid-aarch64.AppImage"},
        {UpdateTarget::MacArm64, "BrokenLiquid-arm64.dmg"}};
    const std::string prefix = std::string(kReleaseDownloads) + "v1.2.0/";
    const std::string start = R"({"tag_name":"1.2.0","html_url":")" + std::string(kReleasePages) +
                              R"(releases/tag/v1.2.0","assets":[)";
    std::string assets;
    for (const auto& [target, name] : installers) {
        if (!assets.empty()) {
            assets += ',';
        }
        assets += R"({"name":")" + name + R"(","browser_download_url":")" + prefix + name +
                  R"(","size":512,"digest":"sha256:)" + std::string(64, 'a') + R"("})";
        if (target == UpdateTarget::WindowsX64) {
            auto missing = parseRelease(start + assets + "]}", kReleaseDownloads, UpdateTarget::WindowsArm64);
            ASSERT_TRUE(missing);
            EXPECT_TRUE(missing->installer.empty());
        }
    }
    for (const auto& [target, name] : installers) {
        const auto release = parseRelease(start + assets + "]}", kReleaseDownloads, target);
        ASSERT_TRUE(release);
        EXPECT_EQ(release->installer, prefix + name);
    }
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
