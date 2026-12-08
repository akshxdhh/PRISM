#pragma once

#include "core/Config.hpp"
#include "core/FrameData.hpp"
#include "utils/Error.hpp"

#include <filesystem>

namespace prism::export_io {

class AsciiExporter {
public:
    static utils::Result<void> validateConfig(const core::ExportConfig& config);
    static utils::Result<void> writeFrameToFile(
        const std::filesystem::path& outputPath,
        const core::AsciiFrame& frame,
        const core::ExportConfig& config
    );
};

}  // namespace prism::export_io
