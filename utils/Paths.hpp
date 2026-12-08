#pragma once

#include <cstddef>
#include <filesystem>

namespace prism::utils {

class Paths {
public:
    static std::filesystem::path executableDir();
    static std::filesystem::path writableDataRoot();
    static std::filesystem::path resolveAssetPath(const std::filesystem::path& relativePath);
    static std::filesystem::path defaultConfigPath();
    static std::filesystem::path defaultLogPath();
    static std::size_t processWorkingSetMB();
};

}  // namespace prism::utils
