// Report a Problem (PLAN.md 12.1): the draft issue and the address that opens it.

#include "core/ProblemReport.h"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>

using namespace bl::report;

TEST(ProblemReport, LastLinesOfTheLog) {
    const auto file = std::filesystem::temp_directory_path() / "bl_tests" / "report-log.txt";
    std::filesystem::create_directories(file.parent_path());
    {
        std::ofstream out(file, std::ios::binary);
        for (int i = 1; i <= 10; ++i) {
            out << "line " << i << "\r\n";
        }
    }
    EXPECT_EQ(lastLines(file, 3), (std::vector<std::string>{"line 8", "line 9", "line 10"}));
    EXPECT_EQ(lastLines(file, 50).size(), 10u);
    EXPECT_TRUE(lastLines(file.parent_path() / "no-such-log.txt", 5).empty());
}

TEST(ProblemReport, DraftSaysWhatItKnows) {
    Facts facts;
    facts.version = "1.2.0";
    facts.system = "Windows 11";
    facts.lastCommand = "Fillet";
    facts.log = {"a", "b"};
    const std::string body = draftBody(facts);
    EXPECT_NE(body.find("### What I did"), std::string::npos);
    EXPECT_NE(body.find("- Version: 1.2.0\n"), std::string::npos);
    EXPECT_NE(body.find("- Last command: Fillet\n"), std::string::npos);
    EXPECT_EQ(body.find("Graphics"), std::string::npos); // not known: not there
    EXPECT_NE(body.find("```text\na\nb\n```\n"), std::string::npos);
}

TEST(ProblemReport, AddressStaysShort) {
    EXPECT_EQ(percentEncoded("a b&c=ü~"), "a%20b%26c%3D%C3%BC~");
    const std::string pages = "https://example.com/repo/";
    EXPECT_EQ(issueUrl(pages, "Crash", "Hi"), pages + "issues/new?title=Crash&body=Hi");

    Facts facts;
    facts.version = "1.2.0";
    for (int i = 0; i < 400; ++i) {
        facts.log.push_back("2026-12-16 08:00:00.000 [info] line " + std::to_string(i));
    }
    const std::string url = issueUrl(pages, "Slow", draftBody(facts), 4000);
    EXPECT_LE(url.size(), 4000u);
    EXPECT_NE(url.find("earlier%20lines%20left%20out"), std::string::npos);
    EXPECT_NE(url.find("line%20399"), std::string::npos); // the newest lines stay
    EXPECT_EQ(url.find("line%200%0A"), std::string::npos);

    // No log to drop: the text itself is cut, never in the middle of a character.
    const std::string words(3000, 'x');
    const std::string cut = issueUrl(pages, "Long", words + "üüüü", 1000);
    EXPECT_LE(cut.size(), 1000u);
    EXPECT_NE(cut.find("cut%20short"), std::string::npos);
    EXPECT_EQ(cut.find("%C3%0A"), std::string::npos);
}
