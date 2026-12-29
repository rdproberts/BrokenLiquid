#include "fabrication/read/Parsing.h"

#include <algorithm>
#include <numbers>

namespace bl::fabrication::read::detail {
namespace {

// Gerber Layer Format 2026.05, aperture macro expressions and primitives.
// Evaluate parameters in file units. Conversion belongs to the primitive,
// since an expression can also be an angle, count or exposure flag.
struct Expression {
    View input;
    const std::map<int, double>& variables;

    double factor(int depth) {
        expect(depth < 64 && !input.empty(), "Missing or too deeply nested macro operand.");
        const char c = input.front();
        if (c == '-' || c == '+') {
            input.remove_prefix(1);
            return (c == '-' ? -1 : 1) * factor(depth + 1);
        }
        if (c == '(') {
            input.remove_prefix(1);
            const auto value = sum(depth + 1);
            expect(input.starts_with(')'), "Unclosed macro expression.");
            input.remove_prefix(1);
            return value;
        }
        if (c == '$') {
            input.remove_prefix(1);
            const auto index = integer(digits(input));
            expect(index > 0, "Invalid macro parameter.");
            auto it = variables.find(index);
            return it == variables.end() ? 0 : it->second;
        }
        return real(decimal(input));
    }

    double product(int depth) {
        double value = factor(depth);
        while (!input.empty() && (input.front() == 'x' || input.front() == 'X' || input.front() == '/')) {
            const char op = input.front();
            input.remove_prefix(1);
            const double term = factor(depth);
            expect(op != '/' || term != 0, "Division by zero in a macro.");
            value = op == '/' ? value / term : value * term;
        }
        return value;
    }

    double sum(int depth) {
        double value = product(depth);
        while (input.starts_with('+') || input.starts_with('-')) {
            const char op = input.front();
            input.remove_prefix(1);
            value += (op == '-' ? -1 : 1) * product(depth);
        }
        return value;
    }

    double eval() {
        const auto value = sum(0);
        expect(input.empty() && std::isfinite(value), "Invalid aperture macro expression.");
        return value;
    }
};

Area vectorLine(Point a, Point b, Length width) {
    const auto d = b - a;
    const double length = std::hypot(double(d.x), double(d.y));
    expect(length > 0 && width > 0, "Invalid macro vector.");
    const Point n{nm(-double(d.y) * width / (2 * length)), nm(double(d.x) * width / (2 * length))};
    return Area({a + n, a - n, b - n, b + n});
}

} // namespace

Area macro(View body, std::vector<double> arguments, Length unit, Plot& report) {
    std::map<int, double> variables;
    for (size_t i = 0; i < arguments.size(); ++i) variables[int(i + 1)] = arguments[i];
    Area result;
    for (auto statement : split(body, '*')) {
        if (statement.empty() || statement.front() == '0') continue;
        if (statement.front() == '$') {
            statement.remove_prefix(1);
            const int index = integer(digits(statement));
            expect(index && statement.starts_with('='), "Invalid macro assignment.");
            variables[index] = Expression{statement.substr(1), variables}.eval();
            continue;
        }
        const auto fields = split(statement, ',');
        const auto code = integer(fields.front());
        std::vector<double> args;
        for (size_t i = 1; i < fields.size(); ++i) args.push_back(Expression{fields[i], variables}.eval());
        const auto length = [&](size_t i) { return nm(args.at(i) * unit); };
        const auto point = [&](size_t i) { return Point{length(i), length(i + 1)}; };
        const auto count = [&](size_t i) {
            const double n = args.at(i);
            expect(n > 0 && n <= 5000 && std::floor(n) == n, "Invalid macro count.");
            return int(n);
        };
        const auto disk = [](Point centre, Length d) {
            expect(d > 0, "Invalid macro diameter.");
            return Area::circle(centre, (d + 1) / 2);
        };
        const auto n = args.size();
        Area ink;
        double rotation = 0;
        if (code == 1) {
            expect(n == 4 || n == 5, "Invalid macro circle.");
            ink = disk(point(2), length(1));
            if (n == 5) rotation = args[4];
        } else if (code == 2 || code == 20) {
            expect(n == 7, "Invalid macro line.");
            if (code == 2) report.legacy.push_back("macro 2");
            ink = vectorLine(point(2), point(4), length(1));
            rotation = args[6];
        } else if (code == 21 || code == 22) {
            expect(n == 6, "Invalid macro rectangle.");
            auto centre = point(3);
            if (code == 22) {
                report.legacy.push_back("macro 22");
                centre = centre + Point{length(1) / 2, length(2) / 2};
            }
            ink = box(centre, length(1), length(2));
            rotation = args[5];
        } else if (code == 4) {
            expect(n >= 11 && n == size_t(2 * count(1) + 5), "Invalid macro outline.");
            planar::Ring vertices;
            for (size_t i = 2; i < n - 1; i += 2) vertices.push_back(point(i));
            expect(vertices.front() == vertices.back(), "Unclosed macro outline.");
            ink = Area(std::move(vertices));
            rotation = args.back();
        } else if (code == 5) {
            expect(n == 6, "Invalid macro polygon.");
            ink = polygon(count(1), point(2), length(4), 0);
            rotation = args[5];
        } else if (code == 7) {
            expect(n == 6, "Invalid thermal.");
            const auto c = point(0);
            const auto outer = length(2), inner = length(3), gap = length(4);
            expect(inner >= 0 && outer > inner && gap > 0 && gap < outer, "Invalid thermal dimensions.");
            ink = disk(c, outer);
            if (inner) ink = ink.subtract(disk(c, inner));
            ink = ink.subtract(box(c, gap, outer)).subtract(box(c, outer, gap));
            rotation = args[5];
        } else if (code == 6) {
            expect(n == 9 && count(5) <= 256, "Invalid moire.");
            report.legacy.push_back("macro 6");
            const auto c = point(0);
            auto d = length(2);
            const auto width = length(3), gap = length(4);
            expect(width > 0 && gap >= 0, "Invalid moire rings.");
            for (int i = 0; i < count(5) && d > 0; ++i) {
                auto ring = disk(c, d);
                d -= 2 * width;
                if (d > 0) ring = ring.subtract(disk(c, d));
                ink = ink.joined(ring);
                d -= 2 * gap;
            }
            if (length(6) && length(7)) {
                ink = ink.joined(box(c, length(6), length(7))).joined(box(c, length(7), length(6)));
            }
            rotation = args[8];
        } else {
            report.unknown.push_back("macro " + std::to_string(code));
            continue;
        }
        if (rotation) ink = moved(ink, {}, rotation);
        const bool always = code == 6 || code == 7;
        expect(always || args[0] == 0 || args[0] == 1, "Invalid primitive exposure.");
        result = !always && args[0] == 0 ? result.subtract(ink) : result.joined(ink);
    }
    return result;
}

} // namespace bl::fabrication::read::detail
