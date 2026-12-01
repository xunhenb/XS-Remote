#pragma once

#include <cassert>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

namespace ra::common {

// 轻量 Result<T>：用于替代本阶段还未启用的 C++23 std::expected。
// 约束：T 不能是引用；错误信息通过 std::string 保存。
// value() 在失败时只触发 assert，因此调用方必须先检查 operator bool()。
template <typename T>
class [[nodiscard]] Result {
    static_assert(!std::is_reference_v<T>, "Result<T> does not support reference types");

public:
    using ValueType = T;

    Result(T value) : m_value(std::move(value)) {}

    Result(const Result&) = default;
    Result(Result&&) noexcept(std::is_nothrow_move_constructible_v<T>) = default;
    Result& operator=(const Result&) = default;
    Result& operator=(Result&&) noexcept(std::is_nothrow_move_assignable_v<T>) = default;
    ~Result() = default;

    [[nodiscard]] static Result failure(std::string message) {
        return Result(FailureTag{}, std::move(message));
    }

    [[nodiscard]] bool hasValue() const noexcept { return m_value.has_value(); }
    [[nodiscard]] explicit operator bool() const noexcept { return hasValue(); }

    [[nodiscard]] T& value() noexcept {
        assert(m_value.has_value());
        return *m_value;
    }

    [[nodiscard]] const T& value() const noexcept {
        assert(m_value.has_value());
        return *m_value;
    }

    [[nodiscard]] T valueOr(T fallback) const {
        return m_value.has_value() ? *m_value : std::move(fallback);
    }

    [[nodiscard]] const std::string& error() const noexcept { return m_error; }

private:
    struct FailureTag {};

    Result(FailureTag, std::string message)
        : m_value(std::nullopt), m_error(std::move(message)) {}

    std::optional<T> m_value;
    std::string m_error;
};

// Result<void> 的成功态没有值，只用一个空错误串表示。
template <>
class [[nodiscard]] Result<void> {
public:
    Result() = default;

    Result(const Result&) = default;
    Result(Result&&) noexcept = default;
    Result& operator=(const Result&) = default;
    Result& operator=(Result&&) noexcept = default;
    ~Result() = default;

    [[nodiscard]] static Result failure(std::string message) {
        if (message.empty()) {
            message = "unknown error";
        }
        return Result(std::move(message));
    }

    [[nodiscard]] bool hasValue() const noexcept { return m_error.empty(); }
    [[nodiscard]] explicit operator bool() const noexcept { return hasValue(); }

    void value() const noexcept {
        assert(hasValue());
    }

    void valueOr() const noexcept {}

    [[nodiscard]] const std::string& error() const noexcept { return m_error; }

private:
    explicit Result(std::string message) : m_error(std::move(message)) {}

    std::string m_error;
};

}  // namespace ra::common
