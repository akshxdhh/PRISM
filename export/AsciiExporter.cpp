#include "export/AsciiExporter.hpp"

#include <format>
#include <fstream>
#include <string>

namespace prism::export_io {

utils::Result<void> AsciiExporter::validateConfig(const core::ExportConfig& config) {
    if (config.outputDirectory.empty()) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Export output directory cannot be empty",
            .context = "AsciiExporter::validateConfig"
        };
    }
    if (config.defaultFormat != "plain_txt" && config.defaultFormat != "ansi_txt") {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Unsupported export format: " + config.defaultFormat,
            .context = "AsciiExporter::validateConfig"
        };
    }
    return utils::Result<void>::ok();
}

utils::Result<void> AsciiExporter::writeFrameToFile(
    const std::filesystem::path& outputPath,
    const core::AsciiFrame& frame,
    const core::ExportConfig& config
) {
    if (auto valid = validateConfig(config); !valid) {
        return valid.error();
    }
    if (frame.empty()) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Cannot export an empty ASCII frame",
            .context = "AsciiExporter::writeFrameToFile"
        };
    }
    if (frame.cells.size() < static_cast<std::size_t>(frame.columns) * static_cast<std::size_t>(frame.rows)) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "ASCII frame cell buffer smaller than dimensions",
            .context = "AsciiExporter::writeFrameToFile"
        };
    }

    std::error_code ec;
    if (outputPath.has_parent_path()) {
        std::filesystem::create_directories(outputPath.parent_path(), ec);
        if (ec) {
            return utils::Error{
                .code = utils::ErrorCode::IoError,
                .message = "Failed to create export directory: " + ec.message(),
                .context = "AsciiExporter::writeFrameToFile"
            };
        }
    }

    std::ofstream out(outputPath, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!out.is_open()) {
        return utils::Error{
            .code = utils::ErrorCode::IoError,
            .message = "Unable to open export file for writing: " + outputPath.string(),
            .context = "AsciiExporter::writeFrameToFile"
        };
    }

    const bool useAnsi = (config.defaultFormat == "ansi_txt");
    for (int y = 0; y < frame.rows; ++y) {
        for (int x = 0; x < frame.columns; ++x) {
            const auto& cell = frame.cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(frame.columns) +
                                           static_cast<std::size_t>(x)];
            if (useAnsi) {
                out << std::format("\x1b[38;2;{};{};{}m{}", cell.r, cell.g, cell.b, cell.glyph);
            } else {
                out << cell.glyph;
            }
        }
        if (useAnsi) {
            out << "\x1b[0m";
        }
        if (y + 1 < frame.rows || config.includeTrailingNewline) {
            out << '\n';
        }
    }

    if (!out.good()) {
        return utils::Error{
            .code = utils::ErrorCode::IoError,
            .message = "Write failure while exporting ASCII frame",
            .context = "AsciiExporter::writeFrameToFile"
        };
    }

    return utils::Result<void>::ok();
}

}  // namespace prism::export_io
