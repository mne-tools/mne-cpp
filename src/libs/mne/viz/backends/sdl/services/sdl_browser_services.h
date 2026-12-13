//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_browser_services.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The host services of mne_viz_sdl in the browser (WebAssembly, D51): files through the browser's file
 *           picker, saved files as downloads, the clipboard and the end of the application.
 *
 * The files never leave the browser: a chosen file or folder is copied into Emscripten's in-memory file system
 * under /home/web_user/files, where the application reads it like any other file. Every file the application writes
 * there (e.g. an anonymized file next to its input) or to /home/web_user/Downloads (where the Save dialog puts it) is
 * handed to the browser once it has not changed for a second: through the File System Access API where the browser
 * has it and the person chose the name and the folder, else as the download of a Blob. There is no process to start and no network channel to open in the browser. The settings live in
 * IndexedDB: the page mounts it at the settings folder before the program starts and stores it every few seconds
 * (scripts/wasm/shell.html.in). The page's side of these services is the JavaScript library sdl_browser_services.js.
 */

#ifndef VIZ_SDL_SDL_BROWSER_SERVICES_H
#define VIZ_SDL_SDL_BROWSER_SERVICES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/host/render_surface.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::sdl::detail
//=============================================================================================================

namespace mne::viz::sdl::detail
{

//=============================================================================================================
/**
 * Starts the browser's side of the host once per page: the clipboard follows the paste events of the page.
 *
 * @since 3.0.0
 */
void start_browser_services();

//=============================================================================================================
/**
 * Hands the event loop to the browser and keeps the caller's stack for the life of the page: throws Emscripten's
 * "unwind" to the browser's event loop, which ends the call without running the destructors of the frames it leaves,
 * and puts the stack pointer back below those frames before anything else runs. The handlers of Emscripten's caught
 * exceptions move the stack pointer up on their way, so without this the next calls into the program would overwrite
 * what the frames of the application, its window and its host keep on the stack.
 *
 * @since 3.0.0
 */
[[noreturn]] void unwind_keeping_stack();

//=============================================================================================================
/**
 * Shows the browser's file picker (Open, Folder) or asks where to save (Save).
 *
 * @param[in] request   What to choose; the filters become the picker's accepted extensions.
 * @param[in] done      Called on the browser's main thread with the paths in the in-memory file system, none when
 *                      the person cancelled; a file written to a saved path goes to the browser (poll_browser_downloads()).
 *
 * @since 3.0.0
 */
void show_browser_file_dialog(const FileDialogRequest& request, std::function<void(const std::vector<std::string>&)> done);

//=============================================================================================================
/**
 * Hands the files the application wrote since the last call to the browser, once each has not changed for a second;
 * looks at most twice a second, and not while a picker copies files in.
 *
 * @since 3.0.0
 */
void poll_browser_downloads();

//=============================================================================================================
/**
 * Tells the page that the first frame is in the canvas (Module.onFirstFrame), so it hides its loading screen.
 *
 * @since 3.0.0
 */
void browser_first_frame();

//=============================================================================================================
/**
 * Tells the page that the application has ended (Module.onApplicationEnded).
 *
 * @since 3.0.0
 */
void browser_application_ended();

//=============================================================================================================
/**
 * Puts text on the browser's clipboard (navigator.clipboard) and keeps it for browser_clipboard_text().
 *
 * @param[in] text  UTF-8 text.
 *
 * @since 3.0.0
 */
void set_browser_clipboard_text(const std::string& text);

//=============================================================================================================
/**
 * @return The text last pasted into the page or copied by the application.
 *
 * @since 3.0.0
 */
std::string browser_clipboard_text();

//=============================================================================================================
/**
 * @param[in] request   A file dialog request.
 *
 * @return The extensions of its filters for the accept attribute of the file picker, e.g. ".fif,.fiff"; empty for
 *         every file.
 *
 * @since 3.0.0
 */
std::string browser_accept_of(const FileDialogRequest& request);

//=============================================================================================================
/**
 * @param[in] request   A Save request.
 *
 * @return The file name the save picker suggests: the name in the request's location, else "untitled" with the
 *         first extension of its filters.
 *
 * @since 3.0.0
 */
std::string browser_suggested_name(const FileDialogRequest& request);

} // namespace mne::viz::sdl::detail

#endif // VIZ_SDL_SDL_BROWSER_SERVICES_H
