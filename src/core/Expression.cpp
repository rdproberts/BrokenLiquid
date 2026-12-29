#include "core/Expression.h"

#include "core/ReadNumber.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numbers>

namespace bl::expr {

struct Node {
    enum class Kind { Number, Name, Negate, Add, Sub, Mul, Div, Pow, Call };
    Kind kind = Kind::Number;
    Quantity q;                                 // Number
    std::string name;                           // Name, Call
    std::vector<std::shared_ptr<const Node>> args;
    int height = 1; // levels in the tree below and including this node
};

namespace {

constexpr double kDegree = std::numbers::pi / 180.0;

// Parsing, evaluating and freeing a tree all recurse through it, so text that nests without end
// (from a damaged or hand-edited file) is refused rather than allowed to run out of stack. Far
// beyond anything typed: 200 brackets deep, or a sum of 200 terms.
constexpr int kMaxNesting = 200;
constexpr const char* kTooComplex = "The expression is too complex";

struct Unit {
    const char* name;
    double factor; // mm or rad
    bool angle;
};
constexpr Unit kUnits[] = {{"mm", 1.0, false},   {"cm", 10.0, false}, {"m", 1000.0, false},
                           {"in", 25.4, false},  {"ft", 304.8, false}, {"deg", kDegree, true},
                           {"rad", 1.0, true}};

struct Function {
    const char* name;
    int minArgs;
    int maxArgs; // -1: any number
};
constexpr Function kFunctions[] = {{"sin", 1, 1},   {"cos", 1, 1},   {"tan", 1, 1},   {"asin", 1, 1},
                                   {"acos", 1, 1},  {"atan", 1, 1},  {"atan2", 2, 2}, {"sqrt", 1, 1},
                                   {"abs", 1, 1},   {"min", 1, -1},  {"max", 1, -1},  {"round", 1, 1},
                                   {"floor", 1, 1}, {"ceil", 1, 1}};

const Function* findFunction(std::string_view name) {
    for (const Function& f : kFunctions) {
        if (name == f.name) {
            return &f;
        }
    }
    return nullptr;
}

bool identStart(char c) {
    const auto u = static_cast<unsigned char>(c);
    return std::isalpha(u) || c == '_' || u >= 0x80;
}
bool identChar(char c) { return identStart(c) || std::isdigit(static_cast<unsigned char>(c)); }

std::string quoted(std::string_view s) { return "'" + std::string(s) + "'"; }

// --- Lexer ---------------------------------------------------------------------------------------

struct Token {
    enum class Kind { Number, Name, LParen, RParen, Comma, Plus, Minus, Star, Slash, Caret, End };
    Kind kind = Kind::End;
    Quantity q;        // Number
    std::string name;  // Name: the full name ("Sketch 2.D1" for "Sketch 2".D1)
    size_t start = 0;  // byte range in the text
    size_t end = 0;
};

class Lexer {
public:
    explicit Lexer(std::string_view s) : m_s(s) {}

    // All tokens, End last; false with `error` on bad input.
    bool run(std::vector<Token>& out, std::string& error) {
        for (;;) {
            skip();
            Token t;
            t.start = m_i;
            if (m_i >= m_s.size()) {
                t.kind = Token::Kind::End;
                t.end = m_i;
                out.push_back(t);
                return true;
            }
            const char c = m_s[m_i];
            if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && m_i + 1 < m_s.size() &&
                                                                 std::isdigit(static_cast<unsigned char>(m_s[m_i + 1])))) {
                if (!number(t, error)) {
                    return false;
                }
            } else if (identStart(c) || c == '"') {
                if (!name(t, error)) {
                    return false;
                }
            } else {
                switch (c) {
                case '(': t.kind = Token::Kind::LParen; break;
                case ')': t.kind = Token::Kind::RParen; break;
                case ',': t.kind = Token::Kind::Comma; break;
                case '+': t.kind = Token::Kind::Plus; break;
                case '-': t.kind = Token::Kind::Minus; break;
                case '*': t.kind = Token::Kind::Star; break;
                case '/': t.kind = Token::Kind::Slash; break;
                case '^': t.kind = Token::Kind::Caret; break;
                default: error = "Unexpected " + quoted(std::string(1, c)); return false;
                }
                ++m_i;
            }
            t.end = m_i;
            out.push_back(t);
        }
    }

private:
    void skip() {
        while (m_i < m_s.size() && std::isspace(static_cast<unsigned char>(m_s[m_i]))) {
            ++m_i;
        }
    }

    bool number(Token& t, std::string& error) {
        const size_t start = m_i;
        while (m_i < m_s.size() && (std::isdigit(static_cast<unsigned char>(m_s[m_i])) || m_s[m_i] == '.')) {
            ++m_i;
        }
        if (m_i < m_s.size() && (m_s[m_i] == 'e' || m_s[m_i] == 'E') && m_i + 1 < m_s.size()) {
            size_t j = m_i + 1;
            if (m_s[j] == '+' || m_s[j] == '-') {
                ++j;
            }
            if (j < m_s.size() && std::isdigit(static_cast<unsigned char>(m_s[j]))) {
                m_i = j;
                while (m_i < m_s.size() && std::isdigit(static_cast<unsigned char>(m_s[m_i]))) {
                    ++m_i;
                }
            }
        }
        const std::string text(m_s.substr(start, m_i - start));
        // Locale-independent, and all of it ("1.2.3" is not a number).
        const auto [end, status] = readNumber(text.data(), text.data() + text.size(), t.q.value);
        if (status != std::errc() || end != text.data() + text.size()) {
            error = "Not a number: " + quoted(text);
            return false;
        }
        t.kind = Token::Kind::Number;
        // An optional unit right after the number.
        if (m_i < m_s.size() && m_s[m_i] == '"') { // 3" (inches) only when directly after
            ++m_i;
            t.q.value *= 25.4;
            t.q.length = 1;
            return true;
        }
        size_t j = m_i;
        while (j < m_s.size() && m_s[j] == ' ') {
            ++j;
        }
        if (m_s.substr(j, 2) == "\xC2\xB0") { // °
            m_i = j + 2;
            t.q.value *= kDegree;
            t.q.angle = 1;
            return true;
        }
        size_t k = j;
        while (k < m_s.size() && std::isalpha(static_cast<unsigned char>(m_s[k]))) {
            ++k;
        }
        if (k > j && (k == m_s.size() || (!identChar(m_s[k]) && m_s[k] != '.'))) {
            const std::string_view word = m_s.substr(j, k - j);
            for (const Unit& u : kUnits) {
                if (word == u.name) {
                    m_i = k;
                    t.q.value *= u.factor;
                    (u.angle ? t.q.angle : t.q.length) = 1;
                    return true;
                }
            }
        }
        return true;
    }

    bool name(Token& t, std::string& error) {
        t.kind = Token::Kind::Name;
        if (m_s[m_i] == '"') {
            const size_t close = m_s.find('"', m_i + 1);
            if (close == std::string_view::npos || close == m_i + 1) {
                error = close == std::string_view::npos ? "A quoted name is missing its closing \""
                                                        : "Empty name \"\"";
                return false;
            }
            t.name = std::string(m_s.substr(m_i + 1, close - m_i - 1));
            m_i = close + 1;
        } else {
            const size_t start = m_i;
            while (m_i < m_s.size() && identChar(m_s[m_i])) {
                ++m_i;
            }
            t.name = std::string(m_s.substr(start, m_i - start));
        }
        // ".Part" suffixes: Sketch1.D1, "Sketch 2".D1
        while (m_i + 1 < m_s.size() && m_s[m_i] == '.' && identChar(m_s[m_i + 1])) {
            const size_t start = ++m_i;
            while (m_i < m_s.size() && identChar(m_s[m_i])) {
                ++m_i;
            }
            t.name += '.';
            t.name += m_s.substr(start, m_i - start);
        }
        return true;
    }

    std::string_view m_s;
    size_t m_i = 0;
};

// --- Parser --------------------------------------------------------------------------------------

using NodePtr = std::shared_ptr<const Node>;

class Parser {
public:
    Parser(std::vector<Token> tokens, std::string_view text) : m_t(std::move(tokens)), m_text(text) {}

    NodePtr parse(std::string& error, std::vector<std::string>& references) {
        NodePtr root = expr(error);
        if (root && peek().kind != Token::Kind::End) {
            error = unexpected();
            root = nullptr;
        }
        references = std::move(m_refs);
        return root;
    }

private:
    const Token& peek() const { return m_t[m_i]; }
    const Token& next() { return m_t[m_i < m_t.size() - 1 ? m_i++ : m_i]; }
    std::string unexpected() const {
        const Token& t = peek();
        if (t.kind == Token::Kind::End) {
            return "The expression ends too soon";
        }
        return "Unexpected " + quoted(m_text.substr(t.start, t.end - t.start));
    }

    static NodePtr make(Node::Kind kind, std::vector<NodePtr> args, std::string& error, std::string name = {}) {
        auto n = std::make_shared<Node>();
        n->kind = kind;
        n->name = std::move(name);
        for (const NodePtr& a : args) {
            n->height = std::max(n->height, a->height + 1);
        }
        n->args = std::move(args);
        if (n->height > kMaxNesting) {
            error = kTooComplex;
            return nullptr;
        }
        return n;
    }

    NodePtr expr(std::string& error) {
        NodePtr left = term(error);
        while (left && (peek().kind == Token::Kind::Plus || peek().kind == Token::Kind::Minus)) {
            const bool add = next().kind == Token::Kind::Plus;
            NodePtr right = term(error);
            if (!right) {
                return nullptr;
            }
            left = make(add ? Node::Kind::Add : Node::Kind::Sub, {left, right}, error);
        }
        return left;
    }

    NodePtr term(std::string& error) {
        NodePtr left = unary(error);
        while (left && (peek().kind == Token::Kind::Star || peek().kind == Token::Kind::Slash)) {
            const bool mul = next().kind == Token::Kind::Star;
            NodePtr right = unary(error);
            if (!right) {
                return nullptr;
            }
            left = make(mul ? Node::Kind::Mul : Node::Kind::Div, {left, right}, error);
        }
        return left;
    }

    // Every way the parser goes deeper (a sign, a power, a bracket, a call) passes through here.
    NodePtr unary(std::string& error) {
        if (m_depth == kMaxNesting) {
            error = kTooComplex;
            return nullptr;
        }
        ++m_depth;
        NodePtr v = signedValue(error);
        --m_depth;
        return v;
    }

    NodePtr signedValue(std::string& error) {
        if (peek().kind == Token::Kind::Plus || peek().kind == Token::Kind::Minus) {
            const bool negate = next().kind == Token::Kind::Minus;
            NodePtr v = unary(error);
            return v && negate ? make(Node::Kind::Negate, {v}, error) : v;
        }
        return power(error);
    }

    NodePtr power(std::string& error) {
        NodePtr base = primary(error);
        if (base && peek().kind == Token::Kind::Caret) {
            next();
            NodePtr exponent = unary(error); // right-associative: 2^3^2 = 2^9
            if (!exponent) {
                return nullptr;
            }
            return make(Node::Kind::Pow, {base, exponent}, error);
        }
        return base;
    }

    NodePtr primary(std::string& error) {
        const Token& t = peek();
        if (t.kind == Token::Kind::Number) {
            auto n = std::make_shared<Node>();
            n->q = next().q;
            return n;
        }
        if (t.kind == Token::Kind::LParen) {
            next();
            NodePtr v = expr(error);
            if (!v) {
                return nullptr;
            }
            if (peek().kind != Token::Kind::RParen) {
                error = peek().kind == Token::Kind::End ? "A ')' is missing" : unexpected();
                return nullptr;
            }
            next();
            return v;
        }
        if (t.kind == Token::Kind::Name) {
            const std::string name = next().name;
            if (peek().kind == Token::Kind::LParen) {
                const Function* f = findFunction(name);
                if (!f) {
                    error = "Unknown function " + quoted(name);
                    return nullptr;
                }
                next();
                std::vector<NodePtr> args;
                if (peek().kind != Token::Kind::RParen) {
                    for (;;) {
                        NodePtr a = expr(error);
                        if (!a) {
                            return nullptr;
                        }
                        args.push_back(a);
                        if (peek().kind != Token::Kind::Comma) {
                            break;
                        }
                        next();
                    }
                }
                if (peek().kind != Token::Kind::RParen) {
                    error = peek().kind == Token::Kind::End ? "A ')' is missing" : unexpected();
                    return nullptr;
                }
                next();
                const int count = static_cast<int>(args.size());
                if (count < f->minArgs || (f->maxArgs >= 0 && count > f->maxArgs)) {
                    error = std::string(f->name) + " takes " +
                            (f->minArgs == f->maxArgs ? std::to_string(f->minArgs)
                                                      : "at least " + std::to_string(f->minArgs)) +
                            (f->minArgs == 1 && f->maxArgs == 1 ? " value" : " values");
                    return nullptr;
                }
                return make(Node::Kind::Call, std::move(args), error, f->name);
            }
            auto n = std::make_shared<Node>();
            if (name == "pi") {
                n->q.value = std::numbers::pi;
                return n;
            }
            n->kind = Node::Kind::Name;
            n->name = name;
            if (std::find(m_refs.begin(), m_refs.end(), name) == m_refs.end()) {
                m_refs.push_back(name);
            }
            return n;
        }
        error = unexpected();
        return nullptr;
    }

    std::vector<Token> m_t;
    std::string_view m_text;
    size_t m_i = 0;
    int m_depth = 0;
    std::vector<std::string> m_refs;
};

// --- Evaluation ----------------------------------------------------------------------------------

struct Context {
    const Expression::Lookup& lookup;
    double lengthUnit;
    std::string* error;

    std::nullopt_t fail(std::string text) const {
        if (error) {
            *error = std::move(text);
        }
        return std::nullopt;
    }
};

bool sameDimension(const Quantity& a, const Quantity& b) { return a.length == b.length && a.angle == b.angle; }

// Brings a plain number to the other value's dimension (a length in document units, an angle in
// degrees) so the two can be added or compared.
bool unify(Quantity& a, Quantity& b, double lengthUnit) {
    if (sameDimension(a, b)) {
        return true;
    }
    auto adopt = [lengthUnit](Quantity& plain, const Quantity& other) {
        if (other.length == 1 && other.angle == 0) {
            plain.value *= lengthUnit;
            plain.length = 1;
            return true;
        }
        if (other.length == 0 && other.angle == 1) {
            plain.value *= kDegree;
            plain.angle = 1;
            return true;
        }
        return false;
    };
    return (a.plain() && adopt(a, b)) || (b.plain() && adopt(b, a));
}

std::optional<Quantity> eval(const Node& n, const Context& cx);

std::optional<Quantity> call(const Node& n, const Context& cx) {
    std::vector<Quantity> a;
    for (const NodePtr& arg : n.args) {
        std::optional<Quantity> v = eval(*arg, cx);
        if (!v) {
            return std::nullopt;
        }
        a.push_back(*v);
    }
    const std::string& f = n.name;
    auto plainResult = [](double v) { return Quantity{v, 0, 0}; };
    auto angleResult = [](double v) { return Quantity{v, 0, 1}; };
    if (f == "sin" || f == "cos" || f == "tan") {
        double x = a[0].value;
        if (a[0].plain()) {
            x *= kDegree; // plain numbers are degrees
        } else if (!(a[0].length == 0 && a[0].angle == 1)) {
            return cx.fail(f + " needs an angle, not " + describe(a[0]));
        }
        return plainResult(f == "sin" ? std::sin(x) : f == "cos" ? std::cos(x) : std::tan(x));
    }
    if (f == "asin" || f == "acos" || f == "atan") {
        if (!a[0].plain()) {
            return cx.fail(f + " needs a plain number, not " + describe(a[0]));
        }
        const double x = a[0].value;
        if (f != "atan" && (x < -1.0 || x > 1.0)) {
            return cx.fail(f + " needs a value from -1 to 1");
        }
        return angleResult(f == "asin" ? std::asin(x) : f == "acos" ? std::acos(x) : std::atan(x));
    }
    if (f == "atan2") {
        if (!unify(a[0], a[1], cx.lengthUnit)) {
            return cx.fail("atan2 needs two values of the same kind, not " + describe(a[0]) + " and " +
                           describe(a[1]));
        }
        return angleResult(std::atan2(a[0].value, a[1].value));
    }
    if (f == "sqrt") {
        if (a[0].length % 2 != 0 || a[0].angle % 2 != 0) {
            return cx.fail("sqrt of " + describe(a[0]) + " has no unit");
        }
        if (a[0].value < 0.0) {
            return cx.fail("sqrt of a negative number");
        }
        return Quantity{std::sqrt(a[0].value), a[0].length / 2, a[0].angle / 2};
    }
    if (f == "abs") {
        Quantity q = a[0];
        q.value = std::abs(q.value);
        return q;
    }
    if (f == "round" || f == "floor" || f == "ceil") {
        // Rounds in the units people read: lengths in the document unit, angles in degrees.
        Quantity q = a[0];
        const double scale = q.length == 1 && q.angle == 0 ? cx.lengthUnit
                             : q.length == 0 && q.angle == 1 ? kDegree
                                                             : 1.0;
        const double x = q.value / scale;
        q.value = (f == "round" ? std::round(x) : f == "floor" ? std::floor(x) : std::ceil(x)) * scale;
        return q;
    }
    if (f == "min" || f == "max") {
        Quantity best = a[0];
        for (size_t i = 1; i < a.size(); ++i) {
            Quantity x = a[i];
            if (!unify(best, x, cx.lengthUnit)) {
                return cx.fail(f + " needs values of the same kind, not " + describe(best) + " and " + describe(x));
            }
            if (f == "min" ? x.value < best.value : x.value > best.value) {
                best = x;
            }
        }
        return best;
    }
    return cx.fail("Unknown function " + quoted(f));
}

std::optional<Quantity> eval(const Node& n, const Context& cx) {
    switch (n.kind) {
    case Node::Kind::Number: return n.q;
    case Node::Kind::Name: {
        std::string why;
        std::optional<Quantity> v = cx.lookup ? cx.lookup(n.name, &why) : std::nullopt;
        if (!v) {
            return cx.fail(why.empty() ? "Unknown name " + quoted(n.name) : why);
        }
        return v;
    }
    case Node::Kind::Negate: {
        std::optional<Quantity> v = eval(*n.args[0], cx);
        if (v) {
            v->value = -v->value;
        }
        return v;
    }
    case Node::Kind::Call: return call(n, cx);
    default: break;
    }
    std::optional<Quantity> a = eval(*n.args[0], cx);
    if (!a) {
        return std::nullopt;
    }
    std::optional<Quantity> b = eval(*n.args[1], cx);
    if (!b) {
        return std::nullopt;
    }
    switch (n.kind) {
    case Node::Kind::Add:
    case Node::Kind::Sub:
        if (!unify(*a, *b, cx.lengthUnit)) {
            return cx.fail(std::string(n.kind == Node::Kind::Add ? "Cannot add " : "Cannot subtract ") +
                           describe(*b) + (n.kind == Node::Kind::Add ? " to " : " from ") + describe(*a));
        }
        a->value = n.kind == Node::Kind::Add ? a->value + b->value : a->value - b->value;
        return a;
    case Node::Kind::Mul: return Quantity{a->value * b->value, a->length + b->length, a->angle + b->angle};
    case Node::Kind::Div:
        if (b->value == 0.0) {
            return cx.fail("Division by zero");
        }
        return Quantity{a->value / b->value, a->length - b->length, a->angle - b->angle};
    case Node::Kind::Pow: {
        if (!b->plain()) {
            return cx.fail("A power needs a plain number, not " + describe(*b));
        }
        if (a->plain()) {
            return Quantity{std::pow(a->value, b->value), 0, 0};
        }
        const double k = std::round(b->value);
        if (std::abs(k - b->value) > 1e-9) {
            return cx.fail(describe(*a) + " can only be raised to a whole power");
        }
        const int p = static_cast<int>(k);
        return Quantity{std::pow(a->value, k), a->length * p, a->angle * p};
    }
    default: return cx.fail("Bad expression");
    }
}

} // namespace

std::string describe(const Quantity& q) {
    if (q.angle == 0) {
        switch (q.length) {
        case 0: return "a plain number";
        case 1: return "a length";
        case 2: return "an area";
        case 3: return "a volume";
        default: break;
        }
    }
    if (q.length == 0 && q.angle == 1) {
        return "an angle";
    }
    std::string s = "a value in ";
    if (q.length != 0) {
        s += "mm^" + std::to_string(q.length);
    }
    if (q.angle != 0) {
        s += std::string(q.length != 0 ? "\xC2\xB7" : "") + "rad^" + std::to_string(q.angle);
    }
    return s;
}

Expression Expression::parse(std::string_view text, std::string* error) {
    Expression e;
    std::string why;
    std::vector<Token> tokens;
    Lexer lexer(text);
    if (!lexer.run(tokens, why)) {
        if (error) {
            *error = why;
        }
        return e;
    }
    if (tokens.size() == 1) {
        if (error) {
            *error = "Enter a value or an expression";
        }
        return e;
    }
    Parser parser(std::move(tokens), text);
    e.m_root = parser.parse(why, e.m_references);
    if (!e.m_root) {
        e.m_references.clear();
        if (error) {
            *error = why;
        }
    }
    return e;
}

std::optional<Quantity> Expression::evaluate(const Lookup& lookup, double lengthUnit, std::string* error) const {
    if (!m_root) {
        if (error) {
            *error = "The expression does not parse";
        }
        return std::nullopt;
    }
    const Context cx{lookup, lengthUnit, error};
    std::optional<Quantity> v = eval(*m_root, cx);
    if (v && !std::isfinite(v->value)) {
        return cx.fail("The result is not a finite number");
    }
    return v;
}

bool isVariableName(std::string_view name) {
    if (name.empty() || !identStart(name[0]) || !std::all_of(name.begin(), name.end(), identChar)) {
        return false;
    }
    if (name == "pi" || findFunction(name)) {
        return false;
    }
    for (const Unit& u : kUnits) {
        if (name == u.name) {
            return false;
        }
    }
    return true;
}

std::string quoteName(std::string_view owner, std::string_view rest) {
    const bool plain = !owner.empty() && identStart(owner[0]) && std::all_of(owner.begin(), owner.end(), identChar);
    std::string s = plain ? std::string(owner) : "\"" + std::string(owner) + "\"";
    if (!rest.empty()) {
        s += '.';
        s += rest;
    }
    return s;
}

std::string renameReferences(std::string_view text, std::string_view oldName, std::string_view newName, Named what) {
    std::vector<Token> tokens;
    std::string error;
    Lexer lexer(text);
    if (oldName.empty() || !lexer.run(tokens, error)) {
        return std::string(text);
    }
    std::string out;
    size_t at = 0;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const Token& t = tokens[i];
        if (t.kind != Token::Kind::Name) {
            continue;
        }
        const bool isCall = i + 1 < tokens.size() && tokens[i + 1].kind == Token::Kind::LParen;
        std::string replacement;
        if (what == Named::Variable) {
            if (t.name != oldName || isCall) {
                continue;
            }
            replacement = quoteName(newName);
        } else if (t.name.size() > oldName.size() && t.name.compare(0, oldName.size(), oldName) == 0 &&
                   t.name[oldName.size()] == '.') {
            replacement = quoteName(newName, std::string_view(t.name).substr(oldName.size() + 1));
        } else {
            continue;
        }
        out += text.substr(at, t.start - at);
        out += replacement;
        at = t.end;
    }
    out += text.substr(at);
    return out;
}

std::optional<double> asLength(const Quantity& q, double lengthUnit, std::string* error) {
    if (q.length == 1 && q.angle == 0) {
        return q.value;
    }
    if (q.plain()) {
        return q.value * lengthUnit;
    }
    if (error) {
        *error = "This needs a length, not " + describe(q);
    }
    return std::nullopt;
}

std::optional<double> asAngle(const Quantity& q, std::string* error) {
    if (q.length == 0 && q.angle == 1) {
        return q.value;
    }
    if (q.plain()) {
        return q.value * kDegree;
    }
    if (error) {
        *error = "This needs an angle, not " + describe(q);
    }
    return std::nullopt;
}

std::optional<double> asNumber(const Quantity& q, std::string* error) {
    if (q.plain()) {
        return q.value;
    }
    if (error) {
        *error = "This needs a plain number, not " + describe(q);
    }
    return std::nullopt;
}

} // namespace bl::expr
