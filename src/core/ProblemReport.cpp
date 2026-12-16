#include "core/ProblemReport.h"

#include <deque>
#include <fstream>

namespace bl::report {

namespace {

constexpr const char* kLogStart = "```text\n";
constexpr const char* kLogEnd = "```\n";

} // namespace

std::vector<std::string> lastLines(const std::filesystem::path& file, std::size_t count) {
    std::deque<std::string> lines;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        if (lines.size() > count) {
            lines.pop_front();
        }
    }
    return {lines.begin(), lines.end()};
}

std::string draftBody(const Facts& facts) {
    std::string body =
        "### What I did\n\n\n### What I expected\n\n\n### What happened instead\n\n\n### Details\n\n";
    const auto fact = [&body](const char* name, const std::string& value) {
        if (!value.empty()) {
            body += std::string("- ") + name + ": " + value + "\n";
        }
    };
    fact("Version", facts.version);
    fact("System", facts.system);
    fact("Graphics", facts.graphics);
    fact("Document", facts.document);
    fact("Last command", facts.lastCommand);
    if (!facts.log.empty()) {
        body += "\nThe last lines of the log:\n\n";
        body += kLogStart;
        for (const std::string& line : facts.log) {
            body += line + "\n";
        }
        body += kLogEnd;
    }
    return body;
}

std::string percentEncoded(const std::string& text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() * 3);
    for (const char c : text) {
        const auto b = static_cast<unsigned char>(c);
        if ((b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') || b == '-' ||
            b == '.' || b == '_' || b == '~') {
            out += c;
        } else {
            out += '%';
            out += kHex[b >> 4];
            out += kHex[b & 15];
        }
    }
    return out;
}

std::string issueUrl(const std::string& pages, const std::string& title, const std::string& body,
                     std::size_t maxLength) {
    const std::string start = pages + "issues/new?title=" + percentEncoded(title) + "&body=";
    const auto fits = [&](const std::string& b) {
        return start.size() + percentEncoded(b).size() <= maxLength;
    };
    if (fits(body)) {
        return start + percentEncoded(body);
    }
    // Drop log lines from the oldest, saying how many went.
    const std::size_t from = body.find(kLogStart);
    const std::size_t to = from == std::string::npos ? std::string::npos : body.find(kLogEnd, from + 1);
    if (to != std::string::npos) {
        const std::size_t first = from + std::string(kLogStart).size();
        std::vector<std::string> lines;
        for (std::size_t at = first; at < to;) {
            const std::size_t end = body.find('\n', at);
            lines.push_back(body.substr(at, end - at));
            at = end + 1;
        }
        for (std::size_t dropped = 1; dropped <= lines.size(); ++dropped) {
            std::string shorter =
                body.substr(0, first) + "(" + std::to_string(dropped) + " earlier lines left out)\n";
            for (std::size_t i = dropped; i < lines.size(); ++i) {
                shorter += lines[i] + "\n";
            }
            shorter += body.substr(to);
            if (fits(shorter)) {
                return start + percentEncoded(shorter);
            }
        }
    }
    // Still too long: cut the body where it fits, never inside a character.
    std::string cut = body;
    while (!cut.empty() && !fits(cut + "\n(cut short)")) {
        // One character off the end: its continuation bytes, then its first.
        while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80) {
            cut.pop_back();
        }
        if (!cut.empty()) {
            cut.pop_back();
        }
    }
    return start + percentEncoded(cut + "\n(cut short)");
}

} // namespace bl::report
