//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_sample_cache.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrowseSampleCache keeps the samples the traces show in blocks around the view, computed ahead on a thread
 *           of its own within a bound of memory.
 */

#ifndef MNE_BROWSE_SAMPLE_CACHE_H
#define MNE_BROWSE_SAMPLE_CACHE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "browse_session.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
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
 * @brief The samples of a recording as the traces show them (browse_segment(): filtered and projected), kept in
 * blocks of block_samples samples around the view and computed ahead of it on a thread of its own.
 *
 * The window tells the cache where the view is and where it moves (set_view()); the cache's thread computes the
 * blocks the view will need, first those it shows, then up to ahead_windows windows in the direction of motion and
 * behind_windows windows against it, and calls the notifier when blocks arrived. The blocks take at most max_bytes()
 * of memory: the bound limits how far ahead the cache computes, and the blocks farthest from the view go first. The
 * window copies what it shows out of the cache (copy()) and, where a command needs the samples at once, computes the
 * missing blocks on its own thread (compute_now()).
 *
 * @since 3.0.0
 */
class BrowseSampleCache
{
public:
    /** The samples of a block, aligned to the recording's first sample. */
    static constexpr int block_samples = 4096;

    /** Windows computed ahead of the view in the direction of motion (forward when it stands). */
    static constexpr int ahead_windows = 6;

    /** Windows computed behind the view. */
    static constexpr int behind_windows = 3;

    /** The default bound of the blocks' memory: 128 MiB. */
    static constexpr std::size_t default_max_bytes = std::size_t{128} << 20U;

    //=========================================================================================================
    /**
     * @param[in] max_bytes     The bound of the blocks' memory (at least the blocks of a window are kept).
     * @param[in] arrived       Called on the cache's thread when blocks arrived; empty for none.
     *
     * @since 3.0.0
     */
    explicit BrowseSampleCache(std::size_t max_bytes = default_max_bytes, std::function<void()> arrived = {});

    /** Stops the cache's thread. @since 3.0.0 */
    ~BrowseSampleCache();

    BrowseSampleCache(const BrowseSampleCache&) = delete;
    BrowseSampleCache& operator=(const BrowseSampleCache&) = delete;
    BrowseSampleCache(BrowseSampleCache&&) = delete;
    BrowseSampleCache& operator=(BrowseSampleCache&&) = delete;

    //=========================================================================================================
    /**
     * Sets what the samples are computed from (BrowseSession::trace_input()): another recording, filter, projector
     * or set of bad channels forgets the blocks. An input with the key of the current one changes nothing.
     *
     * @param[in] input     The input; one without data empties the cache.
     *
     * @since 3.0.0
     */
    void set_input(BrowseTraceInput input);

    //=========================================================================================================
    /**
     * Tells the cache where the view is: its thread computes the blocks around it.
     *
     * @param[in] first         The first sample shown.
     * @param[in] span          The samples shown.
     * @param[in] direction     Where the view moves: forward (positive), backward (negative) or not (0).
     *
     * @since 3.0.0
     */
    void set_view(int first, int span, int direction);

    //=========================================================================================================
    /**
     * @param[in] first     First sample.
     * @param[in] last      Last sample.
     *
     * @return Whether every block of the samples [first, last] (clipped to the recording) is there.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool holds(int first, int last) const;

    //=========================================================================================================
    /**
     * @param[in] sample    A sample.
     * @param[in] first     First sample of the range to look in.
     * @param[in] last      Last sample of the range to look in.
     *
     * @return The longest range within [first, last] around @p sample, or starting after it, whose blocks are all
     *         there; empty (second < first) if there is none.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::pair<int, int> held_range(int sample, int first, int last) const;

    //=========================================================================================================
    /**
     * @param[in] first     First sample.
     * @param[in] last      Last sample; every block of [first, last] must be there (holds()).
     *
     * @return The samples [first, last] as rows of the channels (TraceBuffer::set_rows()); empty if a block is missing.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<std::vector<float>> copy(int first, int last) const;

    //=========================================================================================================
    /**
     * Computes the missing blocks of [first, last] on the calling thread, for a command that needs the samples at
     * once.
     *
     * @param[in] first     First sample.
     * @param[in] last      Last sample.
     *
     * @return The number of blocks it computed.
     *
     * @since 3.0.0
     */
    int compute_now(int first, int last);

    /** @return The bound of the blocks' memory in bytes. @since 3.0.0 */
    [[nodiscard]] std::size_t max_bytes() const noexcept
    {
        return m_maxBytes;
    }

    /** @return The memory the blocks take now, in bytes. @since 3.0.0 */
    [[nodiscard]] std::size_t bytes() const;

    /** @return The number of blocks kept. @since 3.0.0 */
    [[nodiscard]] int block_count() const;

    /** @return The number of blocks computed by the cache's thread since it started. @since 3.0.0 */
    [[nodiscard]] std::uint64_t computed_ahead() const;

    /** @return The number of blocks computed by compute_now() since the cache started. @since 3.0.0 */
    [[nodiscard]] std::uint64_t computed_now() const;

    /** @return Whether the cache's thread has nothing to compute for the view. @since 3.0.0 */
    [[nodiscard]] bool idle() const;

private:
    struct Block
    {
        int first = 0;                        // first sample
        std::vector<std::vector<float>> rows; // [channel][sample]
    };

    void run();
    [[nodiscard]] int block_of(int sample) const;
    [[nodiscard]] std::pair<int, int> block_range(int block) const;
    [[nodiscard]] int block_limit() const;
    [[nodiscard]] std::vector<int> plan() const;
    [[nodiscard]] std::vector<std::shared_ptr<const Block>> compute(const BrowseTraceInput& input, int first_block, int last_block) const;
    void keep(std::vector<std::shared_ptr<const Block>> blocks, std::uint64_t generation);

    const std::size_t m_maxBytes;
    const std::function<void()> m_arrived;

    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    BrowseTraceInput m_input;
    std::uint64_t m_generation = 0;
    std::map<int, std::shared_ptr<const Block>> m_blocks;
    std::set<int> m_busy; // blocks the thread computes
    int m_viewFirst = 0;
    int m_viewSpan = 0;
    int m_direction = 0;
    std::uint64_t m_computedAhead = 0;
    std::uint64_t m_computedNow = 0;
    bool m_stop = false;
    std::thread m_thread;
};

} // namespace mne

#endif // MNE_BROWSE_SAMPLE_CACHE_H
