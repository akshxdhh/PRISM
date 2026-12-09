#include "core/AppState.hpp"
#include "core/Config.hpp"
#include "core/FrameData.hpp"
#include "export/ExportManager.hpp"
#include "rendering/Renderer.hpp"
#include "utils/Log.hpp"
#include "utils/Paths.hpp"
#include "video/BoundedFrameQueue.hpp"
#include "video/FFmpegRAII.hpp"
#include "video/VideoDecoder.hpp"

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <nlohmann/json.hpp>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

struct ResolutionSpec {
    std::string label;
    int width = 1280;
    int height = 720;
};

struct BenchmarkRow {
    std::string resolution;
    int width = 0;
    int height = 0;
    int framesTested = 0;
    std::string previewQuality;
    double decodeFps = 0.0;
    double decodeAvgMs = 0.0;
    double queueLatencyMs = 0.0;
    double previewFps = 0.0;
    double cpuFramePrepMs = 0.0;
    double gpuRenderMs = 0.0;
    int droppedFramesAt60Hz = 0;
    int asciiColumns = 0;
    int asciiRows = 0;
    int previewRenderWidth = 0;
    int previewRenderHeight = 0;
    double exportFps = 0.0;
    double exportRealtimeRatio = 0.0;
    double exportTotalMs = 0.0;
    std::uint64_t exportBytes = 0;
    std::size_t workingSetMB = 0;
};

struct BenchOptions {
    std::vector<ResolutionSpec> resolutions;
    int frames = 30;
    std::string previewQuality = "Balanced";
    std::filesystem::path jsonOut;
    std::filesystem::path csvOut;
    bool runExport = true;
};

struct ScopedFileCleanup {
    std::filesystem::path path;
    ~ScopedFileCleanup() {
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    }
};

std::string detectCpuName() {
#ifdef _WIN32
    HKEY key = nullptr;
    if (RegOpenKeyExA(
            HKEY_LOCAL_MACHINE,
            "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
            0,
            KEY_READ,
            &key
        ) == ERROR_SUCCESS) {
        char buf[256]{};
        DWORD size = sizeof(buf);
        DWORD type = 0;
        const LSTATUS res = RegQueryValueExA(
            key,
            "ProcessorNameString",
            nullptr,
            &type,
            reinterpret_cast<LPBYTE>(buf),
            &size
        );
        RegCloseKey(key);
        if (res == ERROR_SUCCESS && buf[0] != '\0') {
            std::string s(buf);
            while (!s.empty() && s.back() == ' ') {
                s.pop_back();
            }
            return s;
        }
    }
#elif defined(__linux__)
    std::ifstream cpuinfo("/proc/cpuinfo");
    std::string line;
    while (std::getline(cpuinfo, line)) {
        if (line.rfind("model name", 0) == 0) {
            const auto colon = line.find(':');
            if (colon != std::string::npos) {
                std::string val = line.substr(colon + 1);
                const auto first = val.find_first_not_of(" \t");
                if (first != std::string::npos) {
                    return val.substr(first);
                }
            }
        }
    }
#endif
    return "Unknown CPU";
}

bool createDeterministicBenchmarkClip(
    const std::filesystem::path& outputPath,
    int width,
    int height,
    int fps,
    int totalFrames
) {
    AVFormatContext* rawFmt = nullptr;
    const std::string outStr = outputPath.string();
    if (avformat_alloc_output_context2(&rawFmt, nullptr, nullptr, outStr.c_str()) < 0 || rawFmt == nullptr) {
        return false;
    }
    prism::video::AVFormatOutputContextPtr fmt(rawFmt);

    const AVCodec* vCodec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
    const AVCodec* aCodec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (vCodec == nullptr || aCodec == nullptr) {
        return false;
    }

    AVStream* vStream = avformat_new_stream(rawFmt, nullptr);
    AVStream* aStream = avformat_new_stream(rawFmt, nullptr);
    prism::video::AVCodecContextPtr vCtx(avcodec_alloc_context3(vCodec));
    prism::video::AVCodecContextPtr aCtx(avcodec_alloc_context3(aCodec));
    if (!vStream || !aStream || !vCtx || !aCtx) {
        return false;
    }

    vCtx->width = width;
    vCtx->height = height;
    vCtx->time_base = AVRational{1, fps};
    vCtx->framerate = AVRational{fps, 1};
    vCtx->pix_fmt = AV_PIX_FMT_YUV420P;
    vCtx->gop_size = std::max(10, fps);
    vCtx->bit_rate = static_cast<std::int64_t>(width) * static_cast<std::int64_t>(height) * 4LL;
    if ((rawFmt->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        vCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        aCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    aCtx->sample_rate = 48000;
    aCtx->sample_fmt = AV_SAMPLE_FMT_FLTP;
    av_channel_layout_default(&aCtx->ch_layout, 2);
    aCtx->bit_rate = 128000;
    aCtx->time_base = AVRational{1, 48000};

    if (avcodec_open2(vCtx.get(), vCodec, nullptr) < 0 ||
        avcodec_open2(aCtx.get(), aCodec, nullptr) < 0) {
        return false;
    }
    if (avcodec_parameters_from_context(vStream->codecpar, vCtx.get()) < 0 ||
        avcodec_parameters_from_context(aStream->codecpar, aCtx.get()) < 0) {
        return false;
    }
    vStream->time_base = vCtx->time_base;
    aStream->time_base = aCtx->time_base;

    if ((rawFmt->oformat->flags & AVFMT_NOFILE) == 0) {
        if (avio_open(&rawFmt->pb, outStr.c_str(), AVIO_FLAG_WRITE) < 0) {
            return false;
        }
    }
    if (avformat_write_header(rawFmt, nullptr) < 0) {
        return false;
    }

    prism::video::AVFramePtr vFrame(av_frame_alloc());
    prism::video::AVFramePtr aFrame(av_frame_alloc());
    prism::video::AVPacketPtr pkt(av_packet_alloc());
    if (!vFrame || !aFrame || !pkt) {
        return false;
    }

    vFrame->format = vCtx->pix_fmt;
    vFrame->width = width;
    vFrame->height = height;
    aFrame->format = aCtx->sample_fmt;
    aFrame->nb_samples = aCtx->frame_size > 0 ? aCtx->frame_size : 1024;
    av_channel_layout_copy(&aFrame->ch_layout, &aCtx->ch_layout);
    aFrame->sample_rate = aCtx->sample_rate;

    if (av_frame_get_buffer(vFrame.get(), 0) < 0 || av_frame_get_buffer(aFrame.get(), 0) < 0) {
        return false;
    }

    auto drain = [&](AVCodecContext* c, AVStream* s) -> bool {
        while (true) {
            const int r = avcodec_receive_packet(c, pkt.get());
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
            if (r < 0) return false;
            av_packet_rescale_ts(pkt.get(), c->time_base, s->time_base);
            pkt->stream_index = s->index;
            if (av_interleaved_write_frame(rawFmt, pkt.get()) < 0) return false;
        }
    };

    const double durationSec = static_cast<double>(totalFrames) / static_cast<double>(fps);
    const std::int64_t totalSamples = static_cast<std::int64_t>(std::ceil(durationSec * aCtx->sample_rate));
    int nextV = 0;
    std::int64_t nextA = 0;

    while (nextV < totalFrames || nextA < totalSamples) {
        const bool writeV =
            (nextV < totalFrames) &&
            (nextA >= totalSamples || av_compare_ts(nextV, vCtx->time_base, nextA, aCtx->time_base) <= 0);
        if (writeV) {
            if (av_frame_make_writable(vFrame.get()) < 0) return false;
            for (int y = 0; y < height; ++y) {
                std::uint8_t* row = vFrame->data[0] + y * vFrame->linesize[0];
                const std::uint8_t base = static_cast<std::uint8_t>((y * 255 / std::max(1, height) + nextV * 5) & 0xFF);
                std::memset(row, base, static_cast<std::size_t>(width));
                // Moving high-contrast circle/square region to exercise Sobel edge detection
                const int boxX = (nextV * 19) % std::max(1, width - 160);
                const int boxY = (nextV * 11) % std::max(1, height - 160);
                if (y >= boxY && y < boxY + 120) {
                    std::memset(row + boxX, 235, static_cast<std::size_t>(std::min(120, width - boxX)));
                }
            }
            for (int y = 0; y < height / 2; ++y) {
                std::memset(vFrame->data[1] + y * vFrame->linesize[1], static_cast<int>(90 + (nextV * 3) % 70), static_cast<std::size_t>(width / 2));
                std::memset(vFrame->data[2] + y * vFrame->linesize[2], static_cast<int>(160 - (nextV * 2) % 60), static_cast<std::size_t>(width / 2));
            }
            vFrame->pts = nextV++;
            if (avcodec_send_frame(vCtx.get(), vFrame.get()) < 0 || !drain(vCtx.get(), vStream)) return false;
        } else {
            if (av_frame_make_writable(aFrame.get()) < 0) return false;
            const int n = aFrame->nb_samples;
            for (int ch = 0; ch < 2; ++ch) {
                auto* out = reinterpret_cast<float*>(aFrame->data[ch]);
                for (int i = 0; i < n; ++i) {
                    const double t = static_cast<double>(nextA + i) / static_cast<double>(aCtx->sample_rate);
                    out[i] = 0.20f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 440.0 * t));
                }
            }
            aFrame->pts = nextA;
            nextA += n;
            if (avcodec_send_frame(aCtx.get(), aFrame.get()) < 0 || !drain(aCtx.get(), aStream)) return false;
        }
    }

    avcodec_send_frame(vCtx.get(), nullptr);
    if (!drain(vCtx.get(), vStream)) return false;
    avcodec_send_frame(aCtx.get(), nullptr);
    if (!drain(aCtx.get(), aStream)) return false;
    return av_write_trailer(rawFmt) >= 0;
}

std::vector<ResolutionSpec> parseResolutions(std::string_view spec) {
    std::vector<ResolutionSpec> out;
    std::size_t pos = 0;
    while (pos < spec.size()) {
        const auto comma = spec.find(',', pos);
        const std::string_view token = (comma == std::string_view::npos)
            ? spec.substr(pos)
            : spec.substr(pos, comma - pos);
        pos = (comma == std::string_view::npos) ? spec.size() : (comma + 1);

        if (token == "720p") out.push_back({"720p", 1280, 720});
        else if (token == "1080p") out.push_back({"1080p", 1920, 1080});
        else if (token == "1440p") out.push_back({"1440p", 2560, 1440});
        else if (token == "4k" || token == "4K") out.push_back({"4K", 3840, 2160});
    }
    return out;
}

BenchOptions parseArgs(int argc, char** argv) {
    BenchOptions opts;
    opts.resolutions = {
        {"720p", 1280, 720},
        {"1080p", 1920, 1080},
        {"1440p", 2560, 1440},
        {"4K", 3840, 2160}
    };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--resolutions" && i + 1 < argc) {
            auto parsed = parseResolutions(argv[++i]);
            if (!parsed.empty()) opts.resolutions = std::move(parsed);
        } else if (arg == "--frames" && i + 1 < argc) {
            opts.frames = std::clamp(std::atoi(argv[++i]), 5, 600);
        } else if (arg == "--quality" && i + 1 < argc) {
            opts.previewQuality = argv[++i];
        } else if (arg == "--json" && i + 1 < argc) {
            opts.jsonOut = argv[++i];
        } else if (arg == "--csv" && i + 1 < argc) {
            opts.csvOut = argv[++i];
        } else if (arg == "--skip-export") {
            opts.runExport = false;
        }
    }
    return opts;
}

}  // namespace

int main(int argc, char** argv) {
    using Clock = std::chrono::steady_clock;

    const BenchOptions opts = parseArgs(argc, argv);
    prism::utils::Logger::instance().setMinLevel(prism::utils::LogLevel::Warn);

    if (glfwInit() != GLFW_TRUE) {
        std::cerr << "Error: glfwInit() failed\n";
        return 1;
    }

    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    GLFWwindow* window = glfwCreateWindow(1280, 720, "PRISM_BENCH", nullptr, nullptr);
    if (window == nullptr) {
        glfwTerminate();
        std::cerr << "Error: Failed to create OpenGL 4.6 Core context for benchmark.\n";
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(0);

    if (gladLoadGL(glfwGetProcAddress) == 0) {
        glfwDestroyWindow(window);
        glfwTerminate();
        std::cerr << "Error: gladLoadGL failed.\n";
        return 1;
    }

    const auto shaderDir = prism::utils::Paths::resolveAssetPath("shaders");
    prism::rendering::Renderer renderer;
    if (auto initRes = renderer.initialize(shaderDir, "Standard"); !initRes) {
        glfwDestroyWindow(window);
        glfwTerminate();
        std::cerr << "Error: Renderer init failed: " << initRes.error().format() << '\n';
        return 1;
    }

    const auto gpuInfo = renderer.gpuInfo();
    const std::string cpuName = detectCpuName();
    const unsigned int hwThreads = std::thread::hardware_concurrency();

    auto cfg = prism::core::ConfigManager::makeDefault();
    cfg.renderer.previewQuality = opts.previewQuality;
    cfg.renderer.adaptivePreviewResolution = true;
    cfg.renderer.showAsciiPreview = true;

    const std::filesystem::path tempRoot = std::filesystem::temp_directory_path() / "prism_bench_tmp";
    std::error_code ec;
    std::filesystem::create_directories(tempRoot, ec);

    std::vector<BenchmarkRow> results;
    for (const auto& resSpec : opts.resolutions) {
        BenchmarkRow row;
        row.resolution = resSpec.label;
        row.width = resSpec.width;
        row.height = resSpec.height;
        row.framesTested = opts.frames;
        row.previewQuality = opts.previewQuality;

        const std::filesystem::path clipPath = tempRoot / ("bench_" + resSpec.label + ".mp4");
        const ScopedFileCleanup clipGuard{clipPath};
        if (!createDeterministicBenchmarkClip(clipPath, resSpec.width, resSpec.height, 30, opts.frames)) {
            std::cerr << "Warning: Failed to generate clip for " << resSpec.label << '\n';
            continue;
        }

        // 1. Decode benchmark + retain decoded frames for preview upload benchmark
        std::vector<prism::core::VideoFrame> decodedFrames;
        decodedFrames.reserve(static_cast<std::size_t>(opts.frames));
        {
            prism::video::VideoDecoder decoder;
            auto openRes = decoder.open(clipPath);
            if (!openRes) {
                std::cerr << "Warning: Decoder open failed for " << resSpec.label << '\n';
                continue;
            }
            const auto t0 = Clock::now();
            for (int i = 0; i < opts.frames; ++i) {
                prism::core::VideoFrame f;
                auto dRes = decoder.decodeNextFrame(f);
                if (!dRes || !dRes.value()) break;
                decodedFrames.push_back(std::move(f));
            }
            const auto t1 = Clock::now();
            const double decSec = std::max(1e-6, std::chrono::duration<double>(t1 - t0).count());
            if (!decodedFrames.empty()) {
                row.decodeFps = static_cast<double>(decodedFrames.size()) / decSec;
                row.decodeAvgMs = (decSec * 1000.0) / static_cast<double>(decodedFrames.size());
            }
            decoder.close();
        }

        if (decodedFrames.empty()) {
            continue;
        }

        // 2. BoundedFrameQueue push+pop round-trip latency
        {
            prism::video::BoundedFrameQueue queue(8);
            const std::uint64_t gen = queue.generation();
            const auto t0 = Clock::now();
            for (std::size_t i = 0; i < decodedFrames.size(); ++i) {
                prism::core::VideoFrame qf = queue.acquireBuffer();
                qf.width = decodedFrames[i].width;
                qf.height = decodedFrames[i].height;
                qf.ptsSeconds = decodedFrames[i].ptsSeconds;
                qf.frameIndex = decodedFrames[i].frameIndex;
                qf.pixels = decodedFrames[i].pixels;
                (void)queue.push(std::move(qf), gen);
                prism::core::VideoFrame outF;
                if (queue.tryPop(outF)) {
                    queue.recycleFrame(std::move(outF));
                }
            }
            const auto t1 = Clock::now();
            const double qMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
            row.queueLatencyMs = qMs / static_cast<double>(decodedFrames.size());
        }

        // 3. Preview ASCII GPU pipeline benchmark (1280x720 preview viewport)
        {
            renderer.resetTemporalHistory();
            for (int w = 0; w < 3; ++w) {
                renderer.uploadRawOnly(decodedFrames[static_cast<std::size_t>(w) % decodedFrames.size()]);
                renderer.renderViewport(1280, 720, 0.0f, cfg.renderer, cfg.ascii, cfg.effects, true);
            }
            glFinish();

            double sumUploadMs = 0.0;
            double sumRenderMs = 0.0;
            int droppedAt60 = 0;
            const auto t0 = Clock::now();
            for (int i = 0; i < opts.frames; ++i) {
                const auto& f = decodedFrames[static_cast<std::size_t>(i) % decodedFrames.size()];
                const auto u0 = Clock::now();
                renderer.uploadRawOnly(f);
                const auto u1 = Clock::now();
                const auto r0 = Clock::now();
                renderer.renderViewport(
                    1280,
                    720,
                    static_cast<float>(i) / 30.0f,
                    cfg.renderer,
                    cfg.ascii,
                    cfg.effects,
                    true
                );
                glFinish();
                const auto r1 = Clock::now();

                const double uMs = std::chrono::duration<double, std::milli>(u1 - u0).count();
                const double rMs = std::chrono::duration<double, std::milli>(r1 - r0).count();
                sumUploadMs += uMs;
                sumRenderMs += rMs;
                if (uMs + rMs > 16.67) {
                    ++droppedAt60;
                }
            }
            const auto t1 = Clock::now();
            const double totalSec = std::max(1e-6, std::chrono::duration<double>(t1 - t0).count());
            row.previewFps = static_cast<double>(opts.frames) / totalSec;
            row.cpuFramePrepMs = sumUploadMs / static_cast<double>(opts.frames);
            row.gpuRenderMs = sumRenderMs / static_cast<double>(opts.frames);
            row.droppedFramesAt60Hz = droppedAt60;

            const auto grid = renderer.asciiGridDimensions();
            row.asciiColumns = grid.columns;
            row.asciiRows = grid.rows;
            row.previewRenderWidth = renderer.renderWidth();
            row.previewRenderHeight = renderer.renderHeight();
        }

        // Release decoded CPU buffer before offline export memory measurement
        decodedFrames.clear();
        decodedFrames.shrink_to_fit();

        // 4. Offline Export Pipeline Benchmark (independent from preview tier)
        if (opts.runExport) {
            prism::export_io::ExportManager mgr;
            const std::filesystem::path expPath = tempRoot / ("bench_out_" + resSpec.label + ".mp4");
            const ScopedFileCleanup expGuard{expPath};

            prism::export_io::ExportJobConfig job;
            job.sourceVideoPath = clipPath.string();
            job.outputDirectory = tempRoot.string();
            job.baseFileName = "bench_out_" + resSpec.label;
            job.format = prism::export_io::ExportFormat::MP4;
            job.outputWidth = resSpec.width;
            job.outputHeight = resSpec.height;
            job.fps = 30.0;
            job.bitrateKbps = (resSpec.width >= 3840) ? 16000 : 8000;
            job.qualityPercent = 85;
            job.startTimeSeconds = 0.0;
            job.endTimeSeconds = static_cast<double>(opts.frames) / 30.0;
            job.includeAudio = true;
            job.rendererConfig = cfg.renderer;
            job.asciiConfig = cfg.ascii;
            job.effectsConfig = cfg.effects;

            const auto e0 = Clock::now();
            if (auto startRes = mgr.startExport(job); startRes) {
                while (mgr.isActive()) {
                    mgr.stepRenderOnGlThread(renderer);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                const auto e1 = Clock::now();
                const auto prog = mgr.progress();
                if (prog.completed && std::filesystem::exists(prog.outputPath)) {
                    row.exportTotalMs = std::chrono::duration<double, std::milli>(e1 - e0).count();
                    const double expSec = std::max(1e-6, row.exportTotalMs / 1000.0);
                    row.exportFps = static_cast<double>(prog.framesProcessed) / expSec;
                    row.exportRealtimeRatio = row.exportFps / 30.0;
                    row.exportBytes = static_cast<std::uint64_t>(std::filesystem::file_size(prog.outputPath, ec));
                }
            }
            mgr.shutdown(&renderer);
        }

        renderer.refreshGpuMemoryInfo();
        row.workingSetMB = prism::utils::Paths::processWorkingSetMB();
        results.push_back(row);
    }

    // Print summary table
    std::cout << "\nPRISM Performance Benchmark (" << cpuName << " [" << hwThreads << "T] | "
              << gpuInfo.renderer << " | OpenGL " << gpuInfo.glMajor << "." << gpuInfo.glMinor
              << " | Preview=" << opts.previewQuality << ")\n";
    std::cout << std::string(116, '-') << '\n';
    std::cout << std::left
              << std::setw(7) << "Res"
              << std::setw(13) << "DecodeFPS"
              << std::setw(12) << "DecodeMs"
              << std::setw(12) << "QueueMs"
              << std::setw(13) << "PreviewFPS"
              << std::setw(12) << "PrepMs"
              << std::setw(12) << "GpuMs"
              << std::setw(10) << "Drop60"
              << std::setw(13) << "ExportFPS"
              << std::setw(12) << "RAM(MB)"
              << '\n';
    std::cout << std::string(116, '-') << '\n';
    for (const auto& r : results) {
        std::cout << std::left << std::fixed << std::setprecision(2)
                  << std::setw(7) << r.resolution
                  << std::setw(13) << r.decodeFps
                  << std::setw(12) << r.decodeAvgMs
                  << std::setw(12) << r.queueLatencyMs
                  << std::setw(13) << r.previewFps
                  << std::setw(12) << r.cpuFramePrepMs
                  << std::setw(12) << r.gpuRenderMs
                  << std::setw(10) << r.droppedFramesAt60Hz
                  << std::setw(13) << r.exportFps
                  << std::setw(12) << r.workingSetMB
                  << '\n';
    }

    if (!opts.jsonOut.empty()) {
        if (opts.jsonOut.has_parent_path()) {
            std::filesystem::create_directories(opts.jsonOut.parent_path(), ec);
        }
        nlohmann::json root;
        root["system"] = {
            {"cpu", cpuName},
            {"logicalThreads", hwThreads},
            {"gpuRenderer", gpuInfo.renderer},
            {"gpuVendor", gpuInfo.vendor},
            {"glVersion", gpuInfo.glVersion},
            {"vramTotalMB", gpuInfo.vramTotalMB},
            {"vramAvailableMB", gpuInfo.vramAvailableMB},
            {"previewQuality", opts.previewQuality},
            {"framesPerResolution", opts.frames}
        };
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& r : results) {
            arr.push_back({
                {"resolution", r.resolution},
                {"width", r.width},
                {"height", r.height},
                {"decodeFps", r.decodeFps},
                {"decodeAvgMs", r.decodeAvgMs},
                {"queueLatencyMs", r.queueLatencyMs},
                {"previewFps", r.previewFps},
                {"cpuFramePrepMs", r.cpuFramePrepMs},
                {"gpuRenderMs", r.gpuRenderMs},
                {"droppedFramesAt60Hz", r.droppedFramesAt60Hz},
                {"asciiGrid", {r.asciiColumns, r.asciiRows}},
                {"previewRenderResolution", {r.previewRenderWidth, r.previewRenderHeight}},
                {"exportFps", r.exportFps},
                {"exportRealtimeRatio", r.exportRealtimeRatio},
                {"exportTotalMs", r.exportTotalMs},
                {"exportBytes", r.exportBytes},
                {"workingSetMB", r.workingSetMB}
            });
        }
        root["benchmarks"] = std::move(arr);
        std::ofstream jf(opts.jsonOut, std::ios::out | std::ios::trunc);
        if (jf.is_open()) {
            jf << root.dump(2) << '\n';
        }
    }

    if (!opts.csvOut.empty()) {
        if (opts.csvOut.has_parent_path()) {
            std::filesystem::create_directories(opts.csvOut.parent_path(), ec);
        }
        std::ofstream cf(opts.csvOut, std::ios::out | std::ios::trunc);
        if (cf.is_open()) {
            cf << "resolution,width,height,frames,preview_quality,decode_fps,decode_ms,queue_latency_ms,"
                  "preview_fps,cpu_prep_ms,gpu_render_ms,dropped_at_60hz,ascii_cols,ascii_rows,"
                  "export_fps,export_realtime_ratio,export_total_ms,export_bytes,working_set_mb\n";
            for (const auto& r : results) {
                cf << r.resolution << ',' << r.width << ',' << r.height << ',' << r.framesTested << ','
                   << r.previewQuality << ',' << r.decodeFps << ',' << r.decodeAvgMs << ',' << r.queueLatencyMs << ','
                   << r.previewFps << ',' << r.cpuFramePrepMs << ',' << r.gpuRenderMs << ',' << r.droppedFramesAt60Hz << ','
                   << r.asciiColumns << ',' << r.asciiRows << ',' << r.exportFps << ',' << r.exportRealtimeRatio << ','
                   << r.exportTotalMs << ',' << r.exportBytes << ',' << r.workingSetMB << '\n';
            }
        }
    }

    std::filesystem::remove_all(tempRoot, ec);
    renderer.shutdown();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
