#pragma once

#include <string>
#include <utility>
#include <variant>

namespace prism::utils {

enum class ErrorCode {
    None = 0,
    InvalidArgument,
    FileNotFound,
    IoError,
    ParseError,
    ConfigError,
    WindowInitFailed,
    GraphicsInitFailed,
    ShaderCompileError,
    VideoOpenFailed,
    VideoStreamNotFound,
    VideoCodecUnsupported,
    VideoDecodeError,
    ExportError
};

struct Error {
    ErrorCode code = ErrorCode::None;
    std::string message;
    std::string context;

    [[nodiscard]] std::string format() const {
        if (context.empty()) {
            return message;
        }
        return context + ": " + message;
    }
};

template <typename T>
class Result {
public:
    Result(T value) : storage_(std::move(value)) {}
    Result(Error error) : storage_(std::move(error)) {}

    [[nodiscard]] bool hasValue() const noexcept {
        return std::holds_alternative<T>(storage_);
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return hasValue();
    }

    [[nodiscard]] T& value() & {
        return std::get<T>(storage_);
    }

    [[nodiscard]] const T& value() const& {
        return std::get<T>(storage_);
    }

    [[nodiscard]] T&& value() && {
        return std::get<T>(std::move(storage_));
    }

    [[nodiscard]] const Error& error() const& {
        return std::get<Error>(storage_);
    }

private:
    std::variant<T, Error> storage_;
};

template <>
class Result<void> {
public:
    Result() noexcept : ok_(true) {}
    Result(Error error) : ok_(false), error_(std::move(error)) {}

    [[nodiscard]] static Result<void> ok() noexcept {
        return Result<void>();
    }

    [[nodiscard]] bool hasValue() const noexcept {
        return ok_;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return ok_;
    }

    [[nodiscard]] const Error& error() const& noexcept {
        return error_;
    }

private:
    bool ok_ = false;
    Error error_{};
};

}  // namespace prism::utils
