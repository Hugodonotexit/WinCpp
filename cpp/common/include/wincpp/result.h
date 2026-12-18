// Result<T>: a value or an error message already in the user's language. No exceptions cross module borders.
#pragma once
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace wincpp {

struct Error {
    std::wstring message;
};

template <class T>
class [[nodiscard]] Result {
public:
    Result(T value) : v_(std::in_place_index<0>, std::move(value)) {}
    Result(Error e) : v_(std::in_place_index<1>, std::move(e)) {}

    explicit operator bool() const noexcept { return v_.index() == 0; }
    T& value() & { return std::get<0>(v_); }
    const T& value() const& { return std::get<0>(v_); }
    T&& value() && { return std::get<0>(std::move(v_)); }
    const Error& error() const { return std::get<1>(v_); }

private:
    std::variant<T, Error> v_;
};

template <>
class [[nodiscard]] Result<void> {
public:
    Result() = default;
    Result(Error e) : e_(std::move(e)) {}

    explicit operator bool() const noexcept { return !e_.has_value(); }
    const Error& error() const { return *e_; }

private:
    std::optional<Error> e_;
};

} // namespace wincpp
