//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_library_commands.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The library of MNE Inspect on the application's thread (T27.2): the library open, its filter, selection,
 *           comparison and previews (InspectLibrarySession), and the inspect.library.* commands of the registry.
 */

#ifndef MNE_INSPECT_LIBRARY_COMMANDS_H
#define MNE_INSPECT_LIBRARY_COMMANDS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inspect_library.h"
#include "inspect_previews.h"

#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{
class Application;
} // namespace mne::viz

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The library of MNE Inspect as the window shows it: the library open, the filter and the files it lists,
 * the selected file, the two compared, grid or list, and the previews computed in the background.
 *
 * Used on the application's thread; the previews are drawn on threads of their own and handed to it through the
 * dispatcher.
 *
 * @since 3.0.0
 */
class InspectLibrarySession
{
public:
    /** What changed. */
    enum class Change
    {
        Opened,    /**< A library was opened or closed. */
        Listed,    /**< The filter, and so the files listed. */
        Selected,  /**< The selected file. */
        Annotated, /**< A flag, rating or note. */
        Compared,  /**< The two files compared. */
        Previewed, /**< A preview became ready or failed. */
        Layout,    /**< Grid or list. */
        Read       /**< Metadata of files were read, or the scan of the library ended. @since 3.0.0 */
    };

    /** Runs a task on the application's thread. */
    using Dispatcher = std::function<void(std::function<void()> task)>;

    //=========================================================================================================
    /**
     * @param[in] dispatcher    Hands the previews drawn on their threads to the application's thread; empty runs
     *                          them on the drawing thread (tests).
     * @param[in] threads       Threads that draw previews.
     *
     * @since 3.0.0
     */
    explicit InspectLibrarySession(Dispatcher dispatcher = {}, std::size_t threads = 2);
    ~InspectLibrarySession();

    InspectLibrarySession(const InspectLibrarySession&) = delete;
    InspectLibrarySession& operator=(const InspectLibrarySession&) = delete;

    //=========================================================================================================
    /**
     * Shows a library: the whole of it, nothing selected, and asks for the previews of its files.
     *
     * @param[in] library   The library; nothing closes it.
     *
     * @since 3.0.0
     */
    void show(std::optional<InspectLibrary> library);

    /** @return The library open; nullptr if none is. @since 3.0.0 */
    [[nodiscard]] const InspectLibrary* library() const noexcept
    {
        return m_library ? &*m_library : nullptr;
    }

    /** @return The library open, to annotate it; nullptr if none is. @since 3.0.0 */
    [[nodiscard]] InspectLibrary* library() noexcept
    {
        return m_library ? &*m_library : nullptr;
    }

    /** @param[in] filter Which files to list. @since 3.0.0 */
    void set_filter(InspectLibraryFilter filter);

    /** @return The filter. @since 3.0.0 */
    [[nodiscard]] const InspectLibraryFilter& filter() const noexcept
    {
        return m_filter;
    }

    /** @return The files listed. @since 3.0.0 */
    [[nodiscard]] const std::vector<const InspectLibraryItem*>& listed() const noexcept
    {
        return m_listed;
    }

    /** @param[in] id The file to select; empty for none. @since 3.0.0 */
    void select(std::string id);

    /** @return The selected file; empty for none. @since 3.0.0 */
    [[nodiscard]] const std::string& selected() const noexcept
    {
        return m_selected;
    }

    /** @param[in] pair The two files to compare; nothing ends the comparison. @since 3.0.0 */
    void compare(std::optional<std::pair<std::string, std::string>> pair);

    /** @return The two files compared, if any. @since 3.0.0 */
    [[nodiscard]] const std::optional<std::pair<std::string, std::string>>& compared() const noexcept
    {
        return m_compared;
    }

    /** @param[in] list Whether the files are shown as a list, not a grid. @since 3.0.0 */
    void set_list_mode(bool list);

    /** @return Whether the files are shown as a list. @since 3.0.0 */
    [[nodiscard]] bool list_mode() const noexcept
    {
        return m_listMode;
    }

    /** Tells the listeners that a flag, rating or note changed. @since 3.0.0 */
    void annotated();

    /** @return A number that changes with every library shown, so that metadata read for another are left. @since 3.0.0 */
    [[nodiscard]] std::uint64_t generation() const noexcept
    {
        return m_generation;
    }

    //=========================================================================================================
    /**
     * Starts the scan of the library's metadata: the files read are taken with take_metadata() until end_scan().
     *
     * @param[in] job       The job that reads them (app.job, app.cancel).
     * @param[in] total     How many files it reads.
     *
     * @since 3.0.0
     */
    void begin_scan(std::string job, std::size_t total);

    //=========================================================================================================
    /**
     * Takes the metadata of files read off the application's thread.
     *
     * @param[in] generation    The generation() of the library they were read for; for another they are left.
     * @param[in] items         The files with their metadata (inspect_read_metadata()).
     *
     * @since 3.0.0
     */
    void take_metadata(std::uint64_t generation, const std::vector<InspectLibraryItem>& items);

    /** @param[in] generation The generation() of the library scanned. Ends its scan. @since 3.0.0 */
    void end_scan(std::uint64_t generation);

    /** @return The job of the scan running; empty if none runs. @since 3.0.0 */
    [[nodiscard]] const std::string& scan_job() const noexcept
    {
        return m_scanJob;
    }

    /** @return The scan: {"job", "read", "total"} while it runs, else null. @since 3.0.0 */
    [[nodiscard]] JSONValue scan_json() const;

    //=========================================================================================================
    /**
     * @param[in] id    A file.
     *
     * @return Its preview once it is ready or failed; nothing while it is computed or for a file without one.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<InspectPreviewOutcome> preview(const std::string& id) const;

    /** @return The cache of the library's previews. @since 3.0.0 */
    [[nodiscard]] const InspectPreviewCache& cache() const noexcept
    {
        return m_cache;
    }

    /** @return The service that draws them. @since 3.0.0 */
    [[nodiscard]] InspectPreviews& previews() noexcept
    {
        return *m_previews;
    }

    //=========================================================================================================
    /**
     * Takes a preview made elsewhere (e.g. by inspect.library.preview) as ready.
     *
     * @param[in] id        The file.
     * @param[in] outcome   Its preview.
     *
     * @since 3.0.0
     */
    void take_preview(const std::string& id, InspectPreviewOutcome outcome);

    /** @return How many previews are ready, failed and still being computed: {"ready", "cached", "failed", "pending"}. @since 3.0.0 */
    [[nodiscard]] JSONObject preview_counts() const;

    //=========================================================================================================
    /**
     * @param[in] listener  Hears of every change.
     *
     * @return An id for remove_listener().
     *
     * @since 3.0.0
     */
    int add_listener(std::function<void(Change)> listener);

    /** @param[in] id What add_listener() returned. @since 3.0.0 */
    void remove_listener(int id);

    /** @return The state for ui.inspect: library, counts, filter, selection, comparison, layout, previews. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;

private:
    void notify(Change change);
    void relist();

    Dispatcher m_dispatcher;
    std::optional<InspectLibrary> m_library;
    InspectLibraryFilter m_filter;
    std::vector<const InspectLibraryItem*> m_listed;
    std::string m_selected;
    std::optional<std::pair<std::string, std::string>> m_compared;
    bool m_listMode = false;
    InspectPreviewCache m_cache;
    std::map<std::string, InspectPreviewOutcome, std::less<>> m_ready;
    std::map<int, std::function<void(Change)>> m_listeners;
    int m_nextListener = 1;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    std::unique_ptr<InspectPreviews> m_previews;
    std::uint64_t m_generation = 0;
    std::string m_scanJob;
    std::size_t m_scanRead = 0;
    std::size_t m_scanTotal = 0;
};

//=============================================================================================================
/**
 * @brief Registers the commands of MNE Inspect's library.
 *
 * | Id | Does | Effects |
 * |---|---|---|
 * | inspect.library.open | Opens a folder or BIDS dataset as the library: lists its files (computed off the application's thread) and starts inspect.library.scan | configure |
 * | inspect.library.scan | Reads the metadata of the files not read yet, as a job with progress that can be cancelled; kept in the user's cache | configure |
 * | inspect.library.close | Closes the library | configure |
 * | inspect.library.list | Filters the files: search text, subject, session, task, datatype, kind, bad channels, sampling rate, flag, stars | configure |
 * | inspect.library.select | Shows a file with all its metadata in the inspector | configure |
 * | inspect.library.view | Opens a file in the quick viewer (analyze.file.open) | configure |
 * | inspect.library.compare | Compares two files side by side: their metadata and previews | configure |
 * | inspect.library.layout | Shows the files as a grid of previews or a list | configure |
 * | inspect.library.preview | Computes the previews of files, or takes them from the cache (computed off the application's thread) | observe |
 * | inspect.library.flag | Picks or rejects a file | write_file, configure |
 * | inspect.library.rate | Gives a file 0 to 5 stars | write_file, configure |
 * | inspect.library.note | Notes something about a file | write_file, configure |
 *
 * flag, rate and note write the library's annotations in the user's settings (InspectAnnotations::file_of()) and
 * nothing else, never a file of the library; they are the only commands of MNE Inspect that write (inspect_admission()
 * admits them by name).
 *
 * @since 3.0.0
 */
class InspectLibraryCommands
{
public:
    /** The commands that write the library's flags, ratings and notes (in the user's settings), and no other file. @since 3.0.0 */
    static constexpr std::array<std::string_view, 3> kAnnotationWriters = {"inspect.library.flag", "inspect.library.rate", "inspect.library.note"};

    //=========================================================================================================
    /**
     * Registers the commands.
     *
     * @param[in] application   The application; it outlives the commands.
     * @param[in] library       The library's session; it outlives the commands.
     *
     * @since 3.0.0
     */
    InspectLibraryCommands(viz::Application& application, InspectLibrarySession& library);

    /** Cancels the scan running. */
    ~InspectLibraryCommands();

    InspectLibraryCommands(const InspectLibraryCommands&) = delete;
    InspectLibraryCommands& operator=(const InspectLibraryCommands&) = delete;

    /** @return The errors of registering the commands; empty when every command registered. */
    [[nodiscard]] const std::vector<std::string>& errors() const
    {
        return m_errors;
    }

private:
    void add(CommandEntry entry);
    void register_browsing();
    void register_annotations();
    void register_previews();
    [[nodiscard]] std::expected<const InspectLibraryItem*, CommandError> item_of(const JSONObject& params, std::string_view key = "item") const;
    [[nodiscard]] CommandOutcome annotate(const JSONObject& params, const std::function<void(InspectAnnotation&)>& change);

    void register_scan();
    [[nodiscard]] JSONValue start_scan();

    viz::Application& m_application;
    InspectLibrarySession& m_library;
    std::vector<std::string> m_errors;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

} // namespace mne

#endif // MNE_INSPECT_LIBRARY_COMMANDS_H
