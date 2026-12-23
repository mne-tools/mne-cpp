//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_previews.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The previews of MNE Inspect's library (T27.2): thumbnails of raw data, evoked responses, source estimates
 *           and MRI volumes drawn by mne_viz on the CPU, computed on threads of their own and cached on disk.
 */

#ifndef MNE_INSPECT_PREVIEWS_H
#define MNE_INSPECT_PREVIEWS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inspect_library.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @param[in] kind  A kind of file.
 *
 * @return Whether the library draws a preview of it: raw data, evoked responses, source estimates, MRI volumes,
 *         spectra and time-frequency power.
 *
 * @since 3.0.0
 */
bool inspect_has_preview(AnalyzeFileKind kind) noexcept;

//=============================================================================================================
/**
 * Draws the preview of a file, as thumbnails of mne_viz on the CPU:
 *
 * - raw data: the first seconds (at most 3 s) of the good channels of up to three channel types, each type a band of
 *   its channels on top of each other in MNE-Python's colours, demeaned and scaled by the 99.5th percentile;
 * - evoked responses: the butterfly of the first average per channel type with the stimulus at 0 ms;
 * - a source estimate: its hemisphere from the side on the inflated cortex of the subject the file lies beside
 *   (analyze_subject_beside()), coloured at the time of its peak with MNE-Python's automatic limits (96th, 97.5th and
 *   99.95th percentile of |estimate| of both hemispheres), or its course over time without a subject;
 * - an MRI volume: its axial, coronal and sagittal slice through the centre.
 *
 * @param[in] item      The file.
 * @param[in] width     Width of the image, pixels.
 * @param[in] height    Height of the image, pixels.
 *
 * @return The image, or why there is none: Unsupported for a kind without a preview, or the error of reading it.
 *
 * @since 3.0.0
 */
[[nodiscard]] Expected<RasterImage> inspect_render_preview(const InspectLibraryItem& item, int width = 320, int height = 200);

//=============================================================================================================
/**
 * @brief The previews of a library on disk: one PNG per file in a folder of the library under user_cache_dir(),
 * named by a hash of the file's path, size, last write time and bad channels, so a changed file gets a new preview.
 *
 * @since 3.0.0
 */
class InspectPreviewCache
{
public:
    /** Changes when the drawing of previews changes, so old previews are drawn again. @since 3.0.0 */
    static constexpr int kVersion = 2;

    //=========================================================================================================
    /**
     * @param[in] folder    Where the previews are kept; created when the first one is.
     *
     * @since 3.0.0
     */
    explicit InspectPreviewCache(std::filesystem::path folder = {});

    //=========================================================================================================
    /**
     * @param[in] root  The root of a library.
     *
     * @return The cache folder of the library: user_cache_dir()/mne_inspect/previews/\<hash of the root\>.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::filesystem::path folder_of(const std::filesystem::path& root);

    /** @return The folder. @since 3.0.0 */
    [[nodiscard]] const std::filesystem::path& folder() const noexcept
    {
        return m_folder;
    }

    //=========================================================================================================
    /**
     * @param[in] item  A file of the library.
     *
     * @return Where its preview is kept, whether or not it is there yet.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::filesystem::path file_of(const InspectLibraryItem& item) const;

    //=========================================================================================================
    /**
     * Removes the previews no file of the library has any more (files changed or gone).
     *
     * @param[in] items     The files of the library.
     *
     * @return How many were removed.
     *
     * @since 3.0.0
     */
    std::size_t prune(const std::vector<InspectLibraryItem>& items) const;

private:
    std::filesystem::path m_folder;
};

//=============================================================================================================
/**
 * @brief A preview that is ready - its PNG and whether it came from the cache - or why there is none.
 *
 * @since 3.0.0
 */
struct InspectPreview
{
    std::string id{};               /**< The file of the library. */
    std::filesystem::path file{};   /**< The PNG; empty if there is none. */
    bool cached = false;            /**< Whether it was in the cache, not drawn now. */
    double seconds = 0.0;           /**< How long drawing (or finding) it took. */
    std::string error{};            /**< Why there is none; empty if there is one. */
    std::filesystem::path source{}; /**< The recording, to distinguish equal relative ids in different libraries. @since 3.0.0 */

    /** @return Whether there is a preview. @since 3.0.0 */
    [[nodiscard]] bool ok() const noexcept
    {
        return error.empty();
    }
};

/** @brief A preview, or why there is none. @since 3.0.0 */
using InspectPreviewOutcome = InspectPreview;

//=============================================================================================================
/**
 * @brief Computes previews in the background: the files asked for are drawn (or found in the cache) on worker
 * threads of their own, never on the thread that asks, each once at a time; a listener hears of each one ready.
 *
 * @since 3.0.0
 */
class InspectPreviews
{
public:
    /** Hears of a preview ready or failed, on a worker thread. */
    using Listener = std::function<void(const std::string& id, const InspectPreviewOutcome& outcome)>;

    //=========================================================================================================
    /**
     * Starts the workers.
     *
     * @param[in] threads   Worker threads, at least 1.
     *
     * @since 3.0.0
     */
    explicit InspectPreviews(std::size_t threads = 2);

    /** Drops the files not started and waits for those being drawn. */
    ~InspectPreviews();

    InspectPreviews(const InspectPreviews&) = delete;
    InspectPreviews& operator=(const InspectPreviews&) = delete;

    /** @param[in] listener Hears of every preview ready or failed; empty for none. @since 3.0.0 */
    void set_listener(Listener listener);

    //=========================================================================================================
    /**
     * Asks for the preview of a file: one that is asked for or being drawn already is not asked for again.
     *
     * @param[in] item      The file.
     * @param[in] cache     Where its preview is kept.
     *
     * @since 3.0.0
     */
    void request(const InspectLibraryItem& item, const InspectPreviewCache& cache);

    /** Drops every file asked for and not started, e.g. when another library opens. @since 3.0.0 */
    void clear();

    //=========================================================================================================
    /**
     * Waits until no file is asked for or being drawn.
     *
     * @param[in] timeout   How long to wait at most.
     *
     * @return Whether they are all done.
     *
     * @since 3.0.0
     */
    bool wait_idle(std::chrono::milliseconds timeout);

    //=========================================================================================================
    /**
     * Takes files asked for and not started yet back, e.g. for a computation that draws them at once itself.
     *
     * @param[in] ids   The files.
     *
     * @return How many were taken back.
     *
     * @since 3.0.0
     */
    std::size_t take_back(const std::vector<std::string>& ids);

    //=========================================================================================================
    /**
     * Waits until none of some files is asked for or being drawn, e.g. so a computation that needs their previews
     * takes them from the cache rather than drawing them a second time.
     *
     * @param[in] ids       The files.
     * @param[in] timeout   How long to wait at most.
     *
     * @return Whether none of them is.
     *
     * @since 3.0.0
     */
    bool wait_for(const std::vector<std::string>& ids, std::chrono::milliseconds timeout);

    /** @return The files asked for or being drawn. @since 3.0.0 */
    [[nodiscard]] std::size_t pending() const;

    /** @return The ids of the threads that draw, to tell they are not the asking one. @since 3.0.0 */
    [[nodiscard]] std::vector<std::thread::id> worker_ids() const;

    //=========================================================================================================
    /**
     * Finds the preview of a file in the cache, or draws and stores it, on the calling thread.
     *
     * @param[in] item      The file.
     * @param[in] cache     Where its preview is kept.
     *
     * @return The preview, or why there is none.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static InspectPreviewOutcome make(const InspectLibraryItem& item, const InspectPreviewCache& cache);

private:
    struct Task
    {
        InspectLibraryItem item;
        InspectPreviewCache cache;
    };

    void work(const std::stop_token& stop);

    mutable std::mutex m_mutex;
    std::condition_variable_any m_changed;
    std::deque<Task> m_queue;
    std::set<std::pair<std::string, std::filesystem::path>> m_busy;
    Listener m_listener;
    std::vector<std::jthread> m_workers;
};

} // namespace mne

#endif // MNE_INSPECT_PREVIEWS_H
