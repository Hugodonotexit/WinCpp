#include "calc.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace wincpp::calc {

namespace {

constexpr std::wstring_view kFunctions[] = {L"sqrt", L"asin", L"acos", L"atan", L"sin", L"cos", L"tan", L"abs", L"log", L"ln"};
constexpr std::wstring_view kWords[] = {L"exp", L"pi", L"xor", L"and", L"or", L"e", L"mod"};
constexpr double kDegree = std::numbers::pi / 180.0;

/// A whole number small enough that a double holds it exactly.
std::optional<std::int64_t> whole(double v) noexcept {
    double int_part = 0.0;
    if (std::modf(v, &int_part) != 0.0 || !(std::fabs(v) < 9e15)) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(v);
}

/// Whole multiples of 180 degrees come out as exactly zero.
double round14(double v) noexcept {
    return std::round(v * 1e14) / 1e14;
}

int digit_of(wchar_t c, int radix) noexcept {
    int d = -1;
    if (c >= L'0' && c <= L'9') {
        d = c - L'0';
    } else if (c >= L'a' && c <= L'f') {
        d = c - L'a' + 10;
    } else if (c >= L'A' && c <= L'F') {
        d = c - L'A' + 10;
    }
    return d >= 0 && d < radix ? d : -1;
}

class Parser {
public:
    explicit Parser(std::wstring text) : s_(std::move(text)) {}

    std::optional<double> all() {
        const auto v = either();
        if (!v || i_ != s_.size() || !std::isfinite(*v)) {
            return std::nullopt;
        }
        return v;
    }

private:
    using Value = std::optional<double>;

    bool eat(std::wstring_view word) noexcept {
        if (std::wstring_view(s_).substr(i_).starts_with(word)) {
            i_ += word.size();
            return true;
        }
        return false;
    }

    Value either() {
        Value v = exclusive();
        while (v && (eat(L"or") || eat(L"|"))) {
            const Value r = exclusive();
            const auto a = whole(*v), b = r ? whole(*r) : std::nullopt;
            v = a && b ? Value(static_cast<double>(*a | *b)) : std::nullopt;
        }
        return v;
    }

    Value exclusive() {
        Value v = both();
        while (v && eat(L"xor")) {
            const Value r = both();
            const auto a = whole(*v), b = r ? whole(*r) : std::nullopt;
            v = a && b ? Value(static_cast<double>(*a ^ *b)) : std::nullopt;
        }
        return v;
    }

    Value both() {
        Value v = shift();
        while (v && (eat(L"and") || eat(L"&"))) {
            const Value r = shift();
            const auto a = whole(*v), b = r ? whole(*r) : std::nullopt;
            v = a && b ? Value(static_cast<double>(*a & *b)) : std::nullopt;
        }
        return v;
    }

    Value shift() {
        Value v = sum();
        while (v) {
            const bool left = eat(L"<<");
            if (!left && !eat(L">>")) {
                break;
            }
            const Value r = sum();
            const auto a = whole(*v), n = r ? whole(*r) : std::nullopt;
            if (!a || !n || *n < 0 || *n >= 63) {
                return std::nullopt;
            }
            if (!left) {
                v = static_cast<double>(*a >> *n); // arithmetic for negative numbers, as C++20 defines it
                continue;
            }
            const std::int64_t limit = INT64_MAX >> *n;
            if (*a > limit || *a < -limit) {
                return std::nullopt; // would not fit 64 bits
            }
            v = static_cast<double>(*a * (std::int64_t{1} << *n));
        }
        return v;
    }

    Value sum() {
        Value v = product();
        while (v) {
            const bool plus = eat(L"+");
            if (!plus && !eat(L"-")) {
                break;
            }
            const Value r = product();
            v = r ? Value(plus ? *v + *r : *v - *r) : std::nullopt;
        }
        return v;
    }

    Value product() {
        Value v = unary();
        while (v) {
            const int op = eat(L"*") ? 1 : eat(L"/") ? 2 : eat(L"mod") ? 3 : 0;
            if (op == 0) {
                break;
            }
            const Value r = unary();
            v = !r ? std::nullopt : Value(op == 1 ? *v * *r : op == 2 ? *v / *r : std::fmod(*v, *r));
        }
        return v;
    }

    Value unary() {
        if (++depth_ > 100) {
            return std::nullopt; // a pasted wall of brackets must not overflow the stack
        }
        Value v;
        if (eat(L"-")) {
            if (const Value r = unary()) {
                v = -*r;
            }
        } else if (eat(L"+")) {
            v = unary();
        } else if (eat(L"~")) {
            const Value r = unary();
            if (const auto a = r ? whole(*r) : std::nullopt) {
                v = static_cast<double>(~*a);
            }
        } else {
            v = power();
        }
        --depth_;
        return v;
    }

    Value power() {
        Value v = atom();
        while (v) {
            if (eat(L"%")) {
                v = *v / 100.0;
            } else if (eat(L"!")) {
                const auto n = whole(*v);
                if (!n || *n < 0 || *n > 170) {
                    return std::nullopt;
                }
                double f = 1.0;
                for (std::int64_t k = 2; k <= *n; ++k) {
                    f *= static_cast<double>(k);
                }
                v = f;
            } else {
                break;
            }
        }
        if (v && eat(L"^")) {
            const Value r = unary();
            v = r ? Value(std::pow(*v, *r)) : std::nullopt;
        }
        return v;
    }

    Value function(std::wstring_view name, double x) const {
        if (name == L"sqrt") { return std::sqrt(x); }
        if (name == L"sin") { return round14(std::sin(x * kDegree)); }
        if (name == L"cos") { return round14(std::cos(x * kDegree)); }
        if (name == L"tan") {
            if (round14(std::cos(x * kDegree)) == 0.0) {
                return std::nullopt;
            }
            return round14(std::tan(x * kDegree));
        }
        if (name == L"asin") { return std::asin(x) / kDegree; }
        if (name == L"acos") { return std::acos(x) / kDegree; }
        if (name == L"atan") { return std::atan(x) / kDegree; }
        if (name == L"abs") { return std::fabs(x); }
        if (name == L"log") { return std::log10(x); }
        return std::log(x);
    }

    Value atom() {
        for (const std::wstring_view name : kFunctions) {
            if (eat(name)) {
                const Value x = unary();
                return x ? function(name, *x) : std::nullopt;
            }
        }
        if (eat(L"\u221A")) { // the root sign
            const Value x = unary();
            return x ? Value(std::sqrt(*x)) : std::nullopt;
        }
        if (eat(L"exp")) {
            const Value x = unary();
            return x ? Value(std::exp(*x)) : std::nullopt;
        }
        if (eat(L"pi") || eat(L"\u03C0")) {
            return std::numbers::pi;
        }
        if (eat(L"e")) {
            return std::numbers::e;
        }
        if (eat(L"(")) {
            const Value v = either();
            return eat(L")") ? v : std::nullopt;
        }
        for (const auto& [prefix, radix] : {std::pair<std::wstring_view, int>{L"0x", 16}, {L"0b", 2}, {L"0o", 8}}) {
            if (!eat(prefix)) {
                continue;
            }
            std::uint64_t value = 0;
            std::size_t digits = 0;
            // "0xffand1": the a of "and" is not a hex digit
            while (i_ < s_.size() && digit_of(s_[i_], radix) >= 0 && !std::wstring_view(s_).substr(i_).starts_with(L"and")) {
                value = value * static_cast<std::uint64_t>(radix) + static_cast<std::uint64_t>(digit_of(s_[i_], radix));
                if (value > static_cast<std::uint64_t>(INT64_MAX)) {
                    return std::nullopt;
                }
                ++i_;
                ++digits;
            }
            return digits == 0 ? std::nullopt : Value(static_cast<double>(value));
        }
        std::string number;
        bool dot = false, digit = false;
        while (i_ < s_.size() && ((s_[i_] >= L'0' && s_[i_] <= L'9') || s_[i_] == L'.')) {
            if (s_[i_] == L'.') {
                if (dot) {
                    return std::nullopt;
                }
                dot = true;
            } else {
                digit = true;
            }
            number += static_cast<char>(s_[i_++]);
        }
        if (!digit) {
            return std::nullopt;
        }
        if (number.front() == '.') {
            number.insert(number.begin(), '0');
        }
        double v = 0.0;
        const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), v);
        return error == std::errc() ? Value(v) : std::nullopt;
    }

    std::wstring s_;
    std::size_t i_ = 0;
    int depth_ = 0;
};

bool ascii_letter(wchar_t c) noexcept {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

/// What survives of a run of letters: the known words, and for programmers the hex digits and the x, o of a prefix.
void flush(std::wstring& run, std::wstring& out, bool programmer) {
    std::wstring_view rest = run;
    while (!rest.empty()) {
        bool word_found = false;
        const auto take = [&](std::span<const std::wstring_view> words) {
            for (const std::wstring_view word : words) {
                if (!word_found && rest.starts_with(word)) {
                    out += word;
                    rest.remove_prefix(word.size());
                    word_found = true;
                }
            }
        };
        take(kFunctions);
        take(kWords);
        if (word_found) {
            continue;
        }
        // the start of a word stays, or "sqrt" could never be typed: its "s" would vanish before the "q" came
        bool beginning = false;
        for (const auto words : {std::span<const std::wstring_view>(kFunctions), std::span<const std::wstring_view>(kWords)}) {
            for (const std::wstring_view word : words) {
                beginning = beginning || word.starts_with(rest);
            }
        }
        if (beginning) {
            out += rest;
            break;
        }
        const wchar_t first = rest.front();
        if (programmer && std::wstring_view(L"abcdefxoABCDEF").find(first) != std::wstring_view::npos) {
            out += first >= L'A' && first <= L'Z' ? static_cast<wchar_t>(first - L'A' + L'a') : first;
        }
        rest.remove_prefix(1);
    }
    run.clear();
}

std::wstring widen(std::string_view ascii) {
    return std::wstring(ascii.begin(), ascii.end());
}

constexpr Unit kLength[] = {{L"mm", 0.001}, {L"cm", 0.01}, {L"m", 1.0}, {L"km", 1000.0}, {L"in", 0.0254}, {L"ft", 0.3048}, {L"yd", 0.9144}, {L"mi", 1609.344}};
constexpr Unit kMass[] = {{L"g", 0.001}, {L"kg", 1.0}, {L"t", 1000.0}, {L"oz", 0.028349523125}, {L"lb", 0.45359237}};
constexpr Unit kData[] = {{L"bit", 0.125}, {L"B", 1.0}, {L"KB", 1024.0}, {L"MB", 1048576.0}, {L"GB", 1073741824.0}, {L"TB", 1099511627776.0}};
constexpr Unit kSpeed[] = {{L"m/s", 1.0}, {L"km/h", 1.0 / 3.6}, {L"mph", 0.44704}, {L"knot", 0.514444}};
constexpr Unit kArea[] = {{L"cm\u00B2", 0.0001}, {L"m\u00B2", 1.0}, {L"ha", 10000.0}, {L"km\u00B2", 1e6}, {L"ft\u00B2", 0.09290304}, {L"acre", 4046.8564224}};
// temperature is no multiplication: the sizes are not used, convert() handles the three by their place
constexpr Unit kTemperature[] = {{L"\u00B0C", 0.0}, {L"\u00B0F", 1.0}, {L"K", 2.0}};
constexpr std::size_t kTemperatureIndex = 5;
constexpr Category kCategories[] = {
    {Text::calc_length, kLength}, {Text::calc_mass, kMass}, {Text::calc_data, kData},
    {Text::calc_speed, kSpeed}, {Text::calc_area, kArea}, {Text::calc_temperature, kTemperature},
};

} // namespace

std::optional<double> eval(std::wstring_view expression) {
    std::wstring s;
    s.reserve(expression.size());
    for (const wchar_t c : expression) {
        switch (c) {
        case L' ': case L'\t': case L'\r': case L'\n': case L'\u00A0': break;
        case L',': s += L'.'; break;
        case L'\u00D7': s += L'*'; break; // the multiplication sign
        case L'\u00F7': s += L'/'; break; // the division sign
        case L'\u2212': s += L'-'; break; // the minus sign
        default: s += c; break;
        }
    }
    if (s.size() > 1000) {
        return std::nullopt; // also bounds the work on a pasted wall of text
    }
    return Parser(std::move(s)).all();
}

std::wstring clean(std::wstring_view typed, bool programmer) {
    constexpr std::wstring_view kAllowed = L" .,+-*/^%()!&|~<>\u221A\u00D7\u00F7\u2212\u03C0";
    std::wstring out, run;
    for (const wchar_t c : typed) {
        if (ascii_letter(c)) {
            run += c;
            continue;
        }
        flush(run, out, programmer);
        if ((c >= L'0' && c <= L'9') || kAllowed.find(c) != std::wstring_view::npos) {
            out += c;
        }
    }
    flush(run, out, programmer);
    return out;
}

std::wstring show(double value) {
    char buffer[400] = {};
    // 15 significant digits first: what is left of the binary noise goes
    auto done = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::scientific, 14);
    double r = value;
    if (done.ec == std::errc()) {
        std::from_chars(buffer, done.ptr, r);
    }
    r += 0.0; // -0 reads as 0
    const double size = std::fabs(r);
    if (r != 0.0 && !(size >= 1e-9 && size < 1e15)) {
        done = std::to_chars(buffer, buffer + sizeof(buffer), r, std::chars_format::scientific);
        if (done.ec != std::errc()) {
            return L"0";
        }
        const std::string_view text(buffer, static_cast<std::size_t>(done.ptr - buffer));
        const std::size_t e = text.find('e');
        std::string_view exponent = text.substr(e + 1);
        const bool negative = exponent.starts_with('-');
        exponent.remove_prefix(1); // the sign is always written
        while (exponent.size() > 1 && exponent.front() == '0') {
            exponent.remove_prefix(1);
        }
        return L"(" + widen(text.substr(0, e)) + L"*10^" + (negative ? L"-" : L"") + widen(exponent) + L")";
    }
    done = std::to_chars(buffer, buffer + sizeof(buffer), r, std::chars_format::fixed);
    return done.ec == std::errc() ? widen(std::string_view(buffer, static_cast<std::size_t>(done.ptr - buffer))) : L"0";
}

std::wstring bases(double value) {
    const auto whole_value = whole(value);
    if (!whole_value) {
        return {};
    }
    const auto bits = static_cast<std::uint64_t>(*whole_value); // negative numbers in two's complement
    char hex[32] = {}, oct[32] = {}, bin[72] = {};
    const auto hex_end = std::to_chars(hex, hex + sizeof(hex), bits, 16).ptr;
    const auto oct_end = std::to_chars(oct, oct + sizeof(oct), bits, 8).ptr;
    const auto bin_end = std::to_chars(bin, bin + sizeof(bin), bits, 2).ptr;
    std::wstring upper = widen(std::string_view(hex, static_cast<std::size_t>(hex_end - hex)));
    for (wchar_t& c : upper) {
        if (c >= L'a' && c <= L'f') {
            c = static_cast<wchar_t>(c - L'a' + L'A');
        }
    }
    return L"HEX  " + upper + L"\r\nDEC  " + std::to_wstring(*whole_value) + L"\r\nOCT  " + widen(std::string_view(oct, static_cast<std::size_t>(oct_end - oct))) +
           L"\r\nBIN  " + widen(std::string_view(bin, static_cast<std::size_t>(bin_end - bin)));
}

bool is_function(std::wstring_view word) noexcept {
    for (const std::wstring_view name : kFunctions) {
        if (name == word) {
            return true;
        }
    }
    return word == L"exp";
}

std::span<const Category> categories() noexcept {
    return kCategories;
}

std::optional<double> convert(std::size_t category, double value, std::size_t from, std::size_t to) noexcept {
    if (category >= std::size(kCategories)) {
        return std::nullopt;
    }
    const std::span<const Unit> units = kCategories[category].units;
    if (from >= units.size() || to >= units.size()) {
        return std::nullopt;
    }
    if (category == kTemperatureIndex) {
        const double celsius = from == 0 ? value : from == 1 ? (value - 32.0) / 1.8 : value - 273.15;
        return to == 0 ? celsius : to == 1 ? celsius * 1.8 + 32.0 : celsius + 273.15;
    }
    return value * units[from].size / units[to].size;
}

} // namespace wincpp::calc
