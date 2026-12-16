#pragma once

// Report a Problem (PLAN.md 12.1): a draft issue that the user reads, changes and sends from their
// own browser. Nothing here sends anything.

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace bl::report {

// What the draft says about this copy of BrokenLiquid and what it was doing.
struct Facts {
    std::string version;          // "1.2.0 (build ...)"
    std::string system;           // "Windows 11 Version 24H2"
    std::string graphics;         // the OpenGL renderer, when known
    std::string document;         // "part", "assembly", "drawing" or empty
    std::string lastCommand;      // the last command run, e.g. "Fillet"
    std::vector<std::string> log; // the last lines of the log, oldest first
};

// The last `count` lines of a text file (fewer when it is shorter; none when it cannot be read).
std::vector<std::string> lastLines(const std::filesystem::path& file, std::size_t count);

// The issue's text, in Markdown: headings to fill in, then the facts, the log in a code block.
std::string draftBody(const Facts& facts);

// The address that opens a new issue at `pages` (".../BrokenLiquid/") with `title` and `body` filled
// in. Browsers and servers refuse very long addresses, so past `maxLength` characters the log in the
// body loses its oldest lines (it says how many), then the body is cut.
std::string issueUrl(const std::string& pages, const std::string& title, const std::string& body,
                     std::size_t maxLength = 7000);

// `text` with every byte but letters, digits and -._~ written as %XX (UTF-8), for a URL's query.
std::string percentEncoded(const std::string& text);

} // namespace bl::report
