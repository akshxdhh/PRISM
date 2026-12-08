#pragma once

#include "utils/Error.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>

namespace prism::rendering {

class Shader {
public:
    Shader() = default;
    ~Shader();

    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;
    Shader(Shader&& other) noexcept;
    Shader& operator=(Shader&& other) noexcept;

    [[nodiscard]] utils::Result<void> loadFromFiles(
        const std::filesystem::path& vertexPath,
        const std::filesystem::path& fragmentPath
    );
    [[nodiscard]] utils::Result<void> loadFromSource(
        const std::string& vertexSource,
        const std::string& fragmentSource
    );

    void destroy() noexcept;
    void bind() const noexcept;
    static void unbind() noexcept;

    [[nodiscard]] bool isValid() const noexcept { return programId_ != 0; }
    [[nodiscard]] std::uint32_t id() const noexcept { return programId_; }

    void setInt(const char* name, int value) const noexcept;
    void setFloat(const char* name, float value) const noexcept;
    void setVec2(const char* name, float x, float y) const noexcept;
    void setVec4(const char* name, const std::array<float, 4>& v) const noexcept;

private:
    [[nodiscard]] int resolveUniformLocation(const char* name) const noexcept;

    std::uint32_t programId_ = 0;
    mutable std::unordered_map<std::string, int> uniformCache_;
};

}  // namespace prism::rendering
