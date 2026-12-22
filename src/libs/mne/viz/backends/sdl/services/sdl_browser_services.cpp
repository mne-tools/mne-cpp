//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_browser_services.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of the host services of mne_viz_sdl in the browser.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sdl_browser_services.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/eventloop.h>
#else
// The native bridge test supplies the page callbacks, a virtual clock and an isolated filesystem.
#define EMSCRIPTEN_KEEPALIVE
extern "C" double emscripten_get_now();
extern "C" [[noreturn]] void emscripten_unwind_to_js_event_loop();
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::sdl::detail;

//=============================================================================================================
// DEFINE STATIC FUNCTIONS
//=============================================================================================================

namespace
{

/** A dialog the page has not answered yet. */
struct PendingChoice
{
    std::function<void(const std::vector<std::string>&)> done;
    bool picks = false; // the page copies files into the file system until it answers
};

/** Size and time of a file as the last look found it. */
struct FileState
{
    std::uintmax_t size = 0;
    std::filesystem::file_time_type written{};
    bool operator==(const FileState&) const = default;
};

/** A file the application writes, until it has not changed for a while. */
struct Written
{
    FileState state;
    double unchanged_since_ms = 0.0;
};

#ifdef __EMSCRIPTEN__
constexpr std::string_view kFilesFolder = "/home/web_user/files";         // what the file picker copies in
constexpr std::string_view kDownloadsFolder = "/home/web_user/Downloads"; // where saved files go
#else
constexpr std::string_view kFilesFolder = "files";
constexpr std::string_view kDownloadsFolder = "Downloads";
#endif
constexpr double kLookEveryMs = 500.0;  // how often the folders are looked at
constexpr double kUnchangedMs = 1000.0; // a file that kept its size and time this long is written

std::mutex g_mutex;                       // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): the page calls back into C
std::map<int, PendingChoice> g_pending;   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
int g_nextChoice = 1;                     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
int g_picking = 0;                        // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): pickers copying files in
std::map<std::string, FileState> g_known; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): files as the person gave them or as handed out
std::map<std::string, Written> g_written; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
double g_lastLook = 0.0;                  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/** @return The files below the folders of the file picker and of the downloads, with their size and time. */
std::map<std::string, FileState> files_now()
{
    std::map<std::string, FileState> files;
    for (const std::string_view folder : {kFilesFolder, kDownloadsFolder}) {
        std::error_code error;
        for (auto it = std::filesystem::recursive_directory_iterator(folder, error); !error && it != std::filesystem::recursive_directory_iterator();
             it.increment(error)) {
            std::error_code statError;
            if (it->is_regular_file(statError)) {
                FileState state;
                state.size = it->file_size(statError);
                state.written = it->last_write_time(statError);
                if (!statError) {
                    files.emplace(it->path().string(), state);
                }
            }
        }
    }
    return files;
}

/** @return The lines of @p text. */
std::vector<std::string> lines_of(const std::string& text)
{
    std::vector<std::string> lines;
    std::istringstream stream(text);
    for (std::string line; std::getline(stream, line);) {
        if (!line.empty()) {
            lines.push_back(line);
        }
    }
    return lines;
}

} // namespace

//=============================================================================================================
// THE PAGE (sdl_browser_services.js)
//=============================================================================================================

extern "C" {
void mne_viz_sdl_js_start();
void mne_viz_sdl_js_keep_stack();
void mne_viz_sdl_js_pick(int id, int folder, int many, const char* accept);
void mne_viz_sdl_js_save(int id, const char* suggested, const char* accept);
void mne_viz_sdl_js_deliver(const char* path);
void mne_viz_sdl_js_first_frame();
void mne_viz_sdl_js_ended();
void mne_viz_sdl_js_set_clipboard(const char* text);
char* mne_viz_sdl_js_clipboard();
}

//=============================================================================================================

/** The page's answer to a dialog: the chosen paths, one per line, in memory the function frees. */
extern "C" EMSCRIPTEN_KEEPALIVE void mne_viz_sdl_browser_chosen(int id, char* paths)
{
    const std::vector<std::string> chosen = lines_of(paths != nullptr ? std::string(paths) : std::string());
    std::free(paths); // NOLINT(cppcoreguidelines-no-malloc): allocated by stringToNewUTF8
    PendingChoice choice;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        const auto it = g_pending.find(id);
        if (it == g_pending.end()) {
            return;
        }
        choice = std::move(it->second);
        g_pending.erase(it);
        if (choice.picks) {
            // What the person gave is no output of the application
            --g_picking;
            for (auto& [path, state] : files_now()) {
                g_known.insert_or_assign(path, state);
                g_written.erase(path);
            }
        }
    }
    if (choice.done) {
        choice.done(chosen);
    }
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

void mne::viz::sdl::detail::start_browser_services()
{
    mne_viz_sdl_js_start();
}

//=============================================================================================================

void mne::viz::sdl::detail::unwind_keeping_stack()
{
    mne_viz_sdl_js_keep_stack();
    emscripten_unwind_to_js_event_loop();
}

//=============================================================================================================

void mne::viz::sdl::detail::show_browser_file_dialog(const FileDialogRequest& request, std::function<void(const std::vector<std::string>&)> done)
{
    int id = 0;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        id = g_nextChoice++;
        const bool picks = request.kind != FileDialogRequest::Kind::Save;
        g_pending.emplace(id, PendingChoice{std::move(done), picks});
        g_picking += picks ? 1 : 0;
    }
    const std::string accept = browser_accept_of(request);
    switch (request.kind) {
        case FileDialogRequest::Kind::Save:
            mne_viz_sdl_js_save(id, browser_suggested_name(request).c_str(), accept.c_str());
            break;
        case FileDialogRequest::Kind::Folder:
            mne_viz_sdl_js_pick(id, 1, 0, "");
            break;
        case FileDialogRequest::Kind::Open:
            mne_viz_sdl_js_pick(id, 0, request.many ? 1 : 0, accept.c_str());
            break;
    }
}

//=============================================================================================================

void mne::viz::sdl::detail::poll_browser_downloads()
{
    std::vector<std::string> written;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        const double now = emscripten_get_now();
        if (g_picking > 0 || now - g_lastLook < kLookEveryMs) {
            return;
        }
        g_lastLook = now;
        // A new or changed file goes out once it has kept its size and time for a second
        for (const auto& [path, state] : files_now()) {
            if (const auto known = g_known.find(path); known != g_known.end() && known->second == state) {
                g_written.erase(path);
                continue;
            }
            const auto [entry, added] = g_written.try_emplace(path, Written{state, now});
            if (added || entry->second.state != state) {
                entry->second = Written{state, now};
            } else if (now - entry->second.unchanged_since_ms >= kUnchangedMs) {
                written.push_back(path);
                g_known.insert_or_assign(path, state);
                g_written.erase(entry);
            }
        }
    }
    for (const std::string& path : written) {
        mne_viz_sdl_js_deliver(path.c_str());
    }
}

//=============================================================================================================

void mne::viz::sdl::detail::browser_first_frame()
{
    mne_viz_sdl_js_first_frame();
}

//=============================================================================================================

void mne::viz::sdl::detail::browser_application_ended()
{
    mne_viz_sdl_js_ended();
}

//=============================================================================================================

void mne::viz::sdl::detail::set_browser_clipboard_text(const std::string& text)
{
    mne_viz_sdl_js_set_clipboard(text.c_str());
}

//=============================================================================================================

std::string mne::viz::sdl::detail::browser_clipboard_text()
{
    char* text = mne_viz_sdl_js_clipboard();
    std::string result = text != nullptr ? std::string(text) : std::string();
    std::free(text); // NOLINT(cppcoreguidelines-no-malloc): allocated by stringToNewUTF8
    return result;
}

//=============================================================================================================

std::string mne::viz::sdl::detail::browser_accept_of(const FileDialogRequest& request)
{
    std::vector<std::string> extensions;
    for (const FileDialogFilter& filter : request.filters) {
        std::istringstream patterns(filter.pattern);
        for (std::string extension; std::getline(patterns, extension, ';');) {
            if (!extension.empty() && extension != "*" && std::ranges::find(extensions, "." + extension) == extensions.end()) {
                extensions.push_back("." + extension);
            }
        }
    }
    std::string accept;
    for (const std::string& extension : extensions) {
        accept += (accept.empty() ? "" : ",") + extension;
    }
    return accept;
}

//=============================================================================================================

std::string mne::viz::sdl::detail::browser_suggested_name(const FileDialogRequest& request)
{
    if (const std::filesystem::path location(request.location); location.has_filename() && location.has_extension()) {
        return location.filename().string();
    }
    for (const FileDialogFilter& filter : request.filters) {
        const std::string extension = filter.pattern.substr(0, filter.pattern.find(';'));
        if (!extension.empty() && extension != "*") {
            return "untitled." + extension;
        }
    }
    return "untitled";
}
