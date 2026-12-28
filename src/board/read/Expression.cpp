#include "board/read/Expression.h"

#include <charconv>
#include <cmath>

namespace bl::board::read {

Error::Error(Location loc, const std::string& reason)
    : std::runtime_error("Line " + std::to_string(loc.line) + ", column " + std::to_string(loc.column) +
                         ": " + reason),
      where(loc) {}

namespace {

// The public S-Expression Format description defines the tokens and units.
// Bound work before recursing or allocating space for another expression.
struct Parser {
    std::string_view input;
    Location here;
    size_t count = 0;

    char peek() const { return input.empty() ? '\0' : input.front(); }
    char take() {
        const char c = peek();
        if (!c) throw Error(here, input.empty() ? "Unexpected end of file." : "Unexpected zero byte.");
        if (c == '\n') {
            ++here.line;
            here.column = 1;
        } else if ((c & 0xc0) != 0x80) {
            ++here.column;
        }
        input.remove_prefix(1);
        return c;
    }

    static bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

    void skip() {
        while (!input.empty()) {
            if (space(peek())) take();
            else if ((peek() == '#' && here.column == 1) || peek() == ';') {
                while (!input.empty() && take() != '\n') {}
            } else break;
        }
    }

    std::string word() {
        const auto rest = input;
        while (!input.empty() && !space(peek()) && peek() != '(' && peek() != ')' && peek() != '"') {
            take();
        }
        if (rest.size() == input.size()) throw Error(here, "Expected a word.");
        return std::string(rest.substr(0, rest.size() - input.size()));
    }

    std::string quoted() {
        take();
        std::string result;
        while (peek() != '"') {
            char c = take();
            if (c == '\\') {
                c = take();
                switch (c) {
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case '\\':
                case '"': break;
                default: result += '\\'; break;
                }
            }
            result += c;
        }
        take();
        return result;
    }

    Expression read(int depth) {
        if (depth > 96) throw Error(here, "Too many nested lists.");
        if (++count > 2'000'000) throw Error(here, "Too many entries in the board.");
        Expression node;
        node.where = here;
        if (peek() == '(') {
            take();
            skip();
            node.kind = Expression::List;
            node.value = word();
            skip();
            while (peek() != ')') {
                if (input.empty()) throw Error(here, "Missing closing bracket for " + node.value + ".");
                node.children.push_back(read(depth + 1));
                skip();
            }
            take();
        } else if (peek() == '"') {
            node.kind = Expression::String;
            node.value = quoted();
        } else {
            node.value = word();
            std::string_view s = node.value;
            if (s.starts_with('+')) s.remove_prefix(1);
            double n = 0;
            const auto result = std::from_chars(s.data(), s.data() + s.size(), n);
            // Validate the range only when a number is requested. An old
            // hexadecimal timestamp such as 005E9876 is a perfectly good id.
            if (!s.empty() && result.ptr == s.data() + s.size() && result.ec == std::errc{} && std::isfinite(n))
                node.kind = Expression::Number;
        }
        return node;
    }
};

} // namespace

double Expression::number() const {
    if (kind != Number || value.empty()) throw Error(where, "Expected a number.");
    double n = 0;
    const char* begin = value.data() + (value.front() == '+');
    const auto result = std::from_chars(begin, value.data() + value.size(), n);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size() || !std::isfinite(n))
        throw Error(where, "Invalid number.");
    return n;
}

Expression parse(std::string_view input) {
    if (input.starts_with("\xEF\xBB\xBF")) input.remove_prefix(3);
    Parser parser{input};
    parser.skip();
    if (parser.peek() != '(') throw Error(parser.here, "Expected an opening bracket.");
    auto node = parser.read(0);
    parser.skip();
    if (!parser.input.empty()) throw Error(parser.here, "Unexpected text after the last bracket.");
    return node;
}

} // namespace bl::board::read
