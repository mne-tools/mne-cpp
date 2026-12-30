//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_analyze 3.0: the window on the shared application frame in the backend chosen with --backend (qt or
 *           sdl), headless with --headless --control, its registry with --registry-json (D49, D50, D55); the files and subject folders given are opened.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_window.h"

#include <analyze_command_line.h>
#include <analyze_commands.h>
#include <analyze_session.h>

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{
constexpr const char* kBatchUsage = "mne_analyze batch --recipe FILE --bids-root DIR [--output DIR] [--derivatives DIR] [--jobs N] [--subject LABEL] [--session LABEL] [--task LABEL] [--run LABEL]";

int batch_result(const mne::JSONObject& document, int code)
{
    try {
        std::println("{}", mne::JSONDocument(document).to_json(mne::JSONDocument::Compact));
        return std::fflush(stdout) == 0 ? code : 1;
    } catch (const std::system_error&) {
        return 1;
    }
}

int batch_failure(const mne::CommandError& error, int code)
{
    return batch_result({{"command", "analyze.batch.run"}, {"state", "failed"}, {"error", error.to_json()}}, code);
}

int run_batch(mne::viz::Application& application, std::span<char* const> arguments)
{
    if (arguments.size() == 1 && std::string_view(arguments.front()) == "--help") {
        std::println("{}\n"
                     "Output defaults to <dataset>-analyze beside the dataset. Use the same folder to resume.\n"
                     "--derivatives exports a complete raw MEG selection to a new BIDS derivative folder.\n"
                     "--jobs limits simultaneous recordings (default 1). Each active recording needs its own memory.\n"
                     "Prints one JSON job status. Exit 0: all runs succeeded or were reused; 1: batch or run failure; 2: invalid arguments.",
                     kBatchUsage);
        return 0;
    }
    mne::JSONObject params;
    for (std::size_t i = 0; i < arguments.size(); i += 2) {
        const std::string_view option(arguments[i]);
        std::string key;
        if (option == "--recipe" || option == "--subject" || option == "--session" || option == "--task" || option == "--jobs" || option == "--derivatives") {
            key = option.substr(2);
        } else if (option == "--bids-root") {
            key = "bids_root";
        } else if (option == "--output") {
            key = "directory";
        } else if (option == "--run") {
            key = "run_label";
        } else {
            return batch_failure({"invalid_params", std::format("Unknown batch option: {}", option), kBatchUsage}, 2);
        }
        if (params.contains(key) || i + 1 == arguments.size() || !arguments[i + 1][0] || std::string_view(arguments[i + 1]).starts_with("--")) {
            return batch_failure({"invalid_params", std::format("Provide exactly one value for {}.", option), kBatchUsage}, 2);
        }
        if (key == "jobs") {
            const auto jobs = mne::to_int(arguments[i + 1]);
            if (!jobs || *jobs < 1) {
                return batch_failure({"invalid_params", "--jobs requires a positive integer.", kBatchUsage}, 2);
            }
            params.insert(key, *jobs);
        } else {
            params.insert(key, std::string(arguments[i + 1]));
        }
    }
    if (!params.contains("recipe") || !params.contains("bids_root")) {
        return batch_failure({"invalid_params", "Both --recipe and --bids-root are required.", kBatchUsage}, 2);
    }
    if (!params.contains("directory")) {
        std::error_code error;
        const auto root = std::filesystem::canonical(mne::path_from_utf8(params["bids_root"].to_string()), error);
        if (error || root.filename().empty()) {
            return batch_failure({"invalid_params", "Cannot determine the output folder.", "Check --bids-root or specify --output explicitly."}, 2);
        }
        params.insert("directory", mne::utf8_from_path(root) + "-analyze");
    }
    const auto started = application.run("analyze.batch.run", params);
    if (!started) {
        return batch_failure(started.error(), 1);
    }
    const auto id = (*started)["job"].to_std_string();
    // The application thread must deliver the job's completion even without a window or control server.
    for (;;) {
        application.process_posted();
        const auto status = application.job(id);
        if (!status) {
            return batch_failure({"failed", "Batch job not found.", "Retry with the same output folder to resume."}, 1);
        }
        if (status->state != mne::viz::JobState::Running) {
            auto document = status->to_json();
            document.insert("directory", params["directory"]);
            const bool success = status->state == mne::viz::JobState::Done && status->result["failed"].to_integer() == 0;
            return batch_result(document, success ? 0 : 1);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const bool batch = argc > 1 && std::string_view(argv[1]) == "batch";
    if (batch) {
        mne::Log::set_level(mne::Log::Level::Warning);
    }
    mne::viz::Application application(mne::analyze_application_description());
    mne::AnalyzeSession session;
    const mne::AnalyzeCommands commands(application, session);
    if (batch) {
        return run_batch(application, std::span<char* const>(argv + 2, static_cast<std::size_t>(argc - 2)));
    }
    // Files and subject folders given are opened once the window runs; the frame reads its options and a session
    mne::AnalyzeCommandLine line = mne::analyze_command_line(std::span<char* const>(argv, static_cast<std::size_t>(argc)));
    std::vector<char*> frameArgv = line.frame_argv();
    // The window lives as long as the session it follows; each frame (window, headless, --registry-json) gets one
    std::unique_ptr<mne::AnalyzeWindow> window;
    const int code = application.run(static_cast<int>(frameArgv.size()), frameArgv.data(), mne::viz::application_backends(), [&](mne::viz::ApplicationFrame& frame) {
        window.reset();
        window = std::make_unique<mne::AnalyzeWindow>(frame, application, session);
        if (!line.paths.empty()) {
            application.post([&window, paths = std::exchange(line.paths, {})]() {
                if (window) {
                    window->open_paths(paths);
                }
            });
        }
    });
    window.reset();
    return code;
}
