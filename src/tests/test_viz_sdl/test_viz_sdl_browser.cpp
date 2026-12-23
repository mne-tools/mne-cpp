//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_sdl_browser.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Test browser file selection and download delivery without a browser or system dialogs.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/temporary_directory.h>
#include <mne/viz/backends/sdl/services/sdl_browser_services.h>
#include <mne/viz/host/render_surface.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace mne::viz::sdl::detail;

namespace
{
struct Page
{
    int id = 0;
    int folder = 0;
    int many = 0;
    std::string accept;
    std::string suggested;
    double now = 0;
    std::vector<std::string> downloads;
    std::string clipboard;
};

Page& page()
{
    static Page instance;
    return instance;
}

// The bridge owns the memory returned by Emscripten's stringToNewUTF8.
char* page_text(const std::string& text)
{
    auto* buffer = static_cast<char*>(std::malloc(text.size() + 1)); // NOLINT(cppcoreguidelines-no-malloc)
    if (buffer) {
        std::memcpy(buffer, text.c_str(), text.size() + 1);
    }
    return buffer;
}

struct WorkingDirectory
{
    std::filesystem::path previous = std::filesystem::current_path();
    ~WorkingDirectory()
    {
        std::error_code error;
        std::filesystem::current_path(previous, error);
    }
};
} // namespace

extern "C" {
void mne_viz_sdl_browser_chosen(int id, char* paths);
void mne_viz_sdl_js_start()
{
}
void mne_viz_sdl_js_keep_stack()
{
}
void mne_viz_sdl_js_first_frame()
{
}
void mne_viz_sdl_js_ended()
{
}
void mne_viz_sdl_js_pick(int id, int folder, int many, const char* accept)
{
    page().id = id;
    page().folder = folder;
    page().many = many;
    page().accept = accept;
}
void mne_viz_sdl_js_save(int id, const char* suggested, const char* accept)
{
    page().id = id;
    page().suggested = suggested;
    page().accept = accept;
}
void mne_viz_sdl_js_deliver(const char* path)
{
    page().downloads.push_back(std::filesystem::path(path).generic_string());
}
void mne_viz_sdl_js_set_clipboard(const char* text)
{
    page().clipboard = text;
}
char* mne_viz_sdl_js_clipboard()
{
    return page_text(page().clipboard);
}
double emscripten_get_now()
{
    return page().now;
}
[[noreturn]] void emscripten_unwind_to_js_event_loop()
{
    std::fputs("unexpected event loop transition\n", stderr);
    std::exit(EXIT_FAILURE);
}
}

class TestBrowserServices
{
public:
    void routesPickerRepliesAndDeliversOnlyFinishedOutputs()
    {
        const TemporaryDirectory temp;
        MNE_VERIFY(temp.is_valid());
        const WorkingDirectory restore;
        std::filesystem::current_path(temp.path());
        std::filesystem::create_directory("files");
        std::filesystem::create_directory("Downloads");
        FileDialogRequest request;
        request.many = true;
        request.filters = {{"Data", "fif;fiff"}, {"More", "fif;edf"}, {"All", "*"}};
        std::vector<std::string> picked;
        show_browser_file_dialog(request, [&](const auto& names) { picked = names; });
        const int openId = page().id;
        MNE_COMPARE(page().accept, std::string(".fif,.fiff,.edf"));
        MNE_VERIFY(page().many && !page().folder);
        std::ofstream("files/in.fif") << "input";
        page().now = 1500;
        poll_browser_downloads();
        request.kind = FileDialogRequest::Kind::Folder;
        bool cancelled = false;
        show_browser_file_dialog(request, [&](const auto& names) { cancelled = names.empty(); });
        MNE_VERIFY(page().folder && !page().many && page().accept.empty());
        mne_viz_sdl_browser_chosen(page().id, nullptr);
        MNE_VERIFY(cancelled);
        mne_viz_sdl_browser_chosen(openId, page_text("files/in.fif\n\nfiles/in.edf\n"));
        mne_viz_sdl_browser_chosen(openId, nullptr);
        MNE_VERIFY((picked == std::vector<std::string>{"files/in.fif", "files/in.edf"}));

        request.kind = FileDialogRequest::Kind::Save;
        request.location = "Downloads/";
        MNE_COMPARE(browser_suggested_name(request), std::string("untitled.fif"));
        request.location = "Downloads/out.fif";
        show_browser_file_dialog(request, [&](const auto& names) { picked = names; });
        MNE_COMPARE(page().suggested, std::string("out.fif"));
        mne_viz_sdl_browser_chosen(page().id, page_text(request.location));
        MNE_VERIFY(picked.size() == 1 && picked.front() == request.location);
        std::ofstream(request.location) << "first";
        page().now = 2000;
        poll_browser_downloads();
        std::ofstream(request.location, std::ios::app) << "second";
        page().now = 2500;
        poll_browser_downloads();
        page().now = 3000;
        poll_browser_downloads();
        MNE_VERIFY(page().downloads.empty());
        page().now = 3500;
        poll_browser_downloads();
        page().now = 5000;
        poll_browser_downloads();
        MNE_VERIFY(page().downloads == std::vector<std::string>{request.location});
        set_browser_clipboard_text("MEG 1332\nEEG 001");
        MNE_COMPARE(browser_clipboard_text(), std::string("MEG 1332\nEEG 001"));
    }
};

MNE_TEST_MAIN(TestBrowserServices, MNE_TEST(routesPickerRepliesAndDeliversOnlyFinishedOutputs))
