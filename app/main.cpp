#include "app/Application.hpp"

#include "utils/Log.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#ifdef _WIN32
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

namespace {

void showStartupErrorDialog(const std::string& message) {
    const int needed = MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, nullptr, 0);
    if (needed > 1) {
        std::wstring wide(static_cast<std::size_t>(needed - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, wide.data(), needed);
        MessageBoxW(nullptr, wide.c_str(), L"PRISM Startup Error", MB_OK | MB_ICONERROR);
    } else {
        MessageBoxW(nullptr, L"PRISM failed to initialize.", L"PRISM Startup Error", MB_OK | MB_ICONERROR);
    }
}

}  // namespace
#endif

namespace {

prism::app::LaunchOptions parseArgs(int argc, char** argv) {
    prism::app::LaunchOptions opts{};
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--config" && i + 1 < argc) {
            opts.configPath = argv[++i];
        } else if (arg == "--open" && i + 1 < argc) {
            opts.initialVideoPath = argv[++i];
        } else if (arg == "--smoke-frames" && i + 1 < argc) {
            opts.maxFrames = static_cast<std::uint64_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (!arg.starts_with("--") && opts.initialVideoPath.empty()) {
            opts.initialVideoPath = argv[i];
        }
    }
    return opts;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const auto options = parseArgs(argc, argv);

        prism::app::Application app;
        if (auto initRes = app.initialize(options); !initRes) {
            const std::string err = initRes.error().format();
            PRISM_LOG_ERROR("main", "Initialization failed: {}", err);
#ifdef _WIN32
            if (options.maxFrames == 0) {
                showStartupErrorDialog(err);
            }
#endif
            return EXIT_FAILURE;
        }

        return app.run();
    } catch (const std::exception& ex) {
        std::cerr << "[FATAL] Unhandled exception: " << ex.what() << '\n';
#ifdef _WIN32
        showStartupErrorDialog(std::string("Unhandled fatal error: ") + ex.what());
#endif
        return EXIT_FAILURE;
    } catch (...) {
        std::cerr << "[FATAL] Unhandled unknown exception\n";
#ifdef _WIN32
        showStartupErrorDialog("Unhandled unknown fatal error.");
#endif
        return EXIT_FAILURE;
    }
}
