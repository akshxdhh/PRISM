#include "utils/Paths.hpp"

#include <array>
#include <fstream>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <cstdlib>
#include <unistd.h>
#endif

namespace prism::utils {

namespace {

bool isDirectoryWritable(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return false;
    }
    const auto probe = dir / ".prism_write_probe";
    {
        std::ofstream testOut(probe, std::ios::out | std::ios::trunc);
        if (!testOut.is_open()) {
            return false;
        }
    }
    std::filesystem::remove(probe, ec);
    return true;
}

std::filesystem::path computeWritableDataRoot() {
    const auto exeDir = Paths::executableDir();
    std::error_code ec;
    if (std::filesystem::exists(exeDir / "portable.flag", ec) || isDirectoryWritable(exeDir / "config")) {
        return exeDir;
    }

#ifdef _WIN32
    wchar_t localAppData[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::filesystem::path(localAppData) / "PRISM";
    }
#elif defined(__linux__)
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg != nullptr && xdg[0] != '\0') {
        return std::filesystem::path(xdg) / "PRISM";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        return std::filesystem::path(home) / ".local" / "share" / "PRISM";
    }
#endif
    return exeDir;
}

}  // namespace

std::filesystem::path Paths::writableDataRoot() {
    static const std::filesystem::path cached = computeWritableDataRoot();
    return cached;
}

std::size_t Paths::processWorkingSetMB() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)) != 0) {
        return static_cast<std::size_t>(pmc.WorkingSetSize / (1024u * 1024u));
    }
#elif defined(__linux__)
    std::ifstream statm("/proc/self/statm");
    std::size_t totalPages = 0;
    std::size_t residentPages = 0;
    if (statm >> totalPages >> residentPages) {
        const long pageBytes = sysconf(_SC_PAGESIZE);
        if (pageBytes > 0) {
            return (residentPages * static_cast<std::size_t>(pageBytes)) / (1024u * 1024u);
        }
    }
#endif
    return 0;
}

std::filesystem::path Paths::executableDir() {
#ifdef _WIN32
    std::vector<wchar_t> buffer(MAX_PATH);
    DWORD len = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    while (len == buffer.size() && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        buffer.resize(buffer.size() * 2);
        len = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    }
    if (len > 0) {
        return std::filesystem::path(buffer.data(), buffer.data() + len).parent_path();
    }
#elif defined(__linux__)
    std::vector<char> buffer(4096);
    const ssize_t len = readlink("/proc/self/exe", buffer.data(), buffer.size() - 1);
    if (len > 0) {
        buffer[static_cast<std::size_t>(len)] = '\0';
        return std::filesystem::path(buffer.data()).parent_path();
    }
#endif
    return std::filesystem::current_path();
}

std::filesystem::path Paths::resolveAssetPath(const std::filesystem::path& relativePath) {
    if (relativePath.is_absolute() && std::filesystem::exists(relativePath)) {
        return relativePath;
    }

    const std::filesystem::path exeDir = executableDir();
    const std::filesystem::path cwd = std::filesystem::current_path();

    const std::array<std::filesystem::path, 2> roots = {exeDir, cwd};
    for (const auto& start : roots) {
        std::filesystem::path probe = start;
        for (int depth = 0; depth < 6; ++depth) {
            const auto direct = probe / relativePath;
            if (std::filesystem::exists(direct)) {
                return std::filesystem::weakly_canonical(direct);
            }
            const auto underAssets = probe / "assets" / relativePath;
            if (std::filesystem::exists(underAssets)) {
                return std::filesystem::weakly_canonical(underAssets);
            }
            if (!probe.has_parent_path() || probe == probe.parent_path()) {
                break;
            }
            probe = probe.parent_path();
        }
    }

    return exeDir / "assets" / relativePath;
}

std::filesystem::path Paths::defaultConfigPath() {
    return writableDataRoot() / "config" / "prism_config.json";
}

std::filesystem::path Paths::defaultLogPath() {
    return writableDataRoot() / "logs" / "prism.log";
}

}  // namespace prism::utils
