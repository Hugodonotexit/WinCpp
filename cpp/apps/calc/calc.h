// The calculator's arithmetic: expressions, what may be typed, how a result reads, unit conversion.
// Pure functions with tests; nothing here calls Windows.
#pragma once
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <wincpp/text.h>

namespace wincpp::calc {

/// The value of an expression. Operators by rising precedence: or, xor, and, shifts, then + -, * / mod, ^, functions.
/// Trigonometry is in degrees; a comma is a decimal point. No value for a bad expression or a result that is not finite.
std::optional<double> eval(std::wstring_view expression);

/// What may stand in the field: digits, operators, the words the buttons write and, for programmers, hex literals.
std::wstring clean(std::wstring_view typed, bool programmer);

/// 15 significant digits, so that 0.1+0.2 reads as 0.3. The output parses back with eval().
std::wstring show(double value);

/// The value in the four bases, one per line; empty for fractions.
std::wstring bases(double value);

/// Whether `word` is a function the buttons write with an opening bracket ("sin", "sqrt", "exp", ...).
bool is_function(std::wstring_view word) noexcept;

struct Unit {
    std::wstring_view name;
    double size; // in the category's base unit
};
struct Category {
    Text name;
    std::span<const Unit> units;
};
std::span<const Category> categories() noexcept;
/// No value for a category or unit that does not exist.
std::optional<double> convert(std::size_t category, double value, std::size_t from, std::size_t to) noexcept;

} // namespace wincpp::calc
