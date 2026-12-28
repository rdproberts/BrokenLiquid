#pragma once

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace bl::board::read {

struct Location {
    size_t line = 1, column = 1;
};

class Error : public std::runtime_error {
public:
    Error(Location where, const std::string& reason);
    Location where;
};

// A list keeps its first token as its name. Preserve the spelling of numbers
// too, since a numeric-looking token may be a pad name or a timestamp.
struct Expression {
    enum Kind { List, Word, String, Number };
    Location where;
    Kind kind = Word;
    std::string value;
    std::vector<Expression> children;

    double number() const;
};

Expression parse(std::string_view input);

} // namespace bl::board::read
