//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shared_display_memory.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SharedDisplayMemory and SharedDisplayMemoryProvider: display rings in named shared memory.
 *
 * The acquisition service (mne_scan --headless) runs the graph; the window that shows its live data is another
 * process. A DisplayOutput whose Settings::memory is a SharedDisplayMemoryProvider lays its DisplayRing out in a named
 * shared-memory segment (SharedMemorySegment of mne_base); a reader in the window maps the segment by its name
 * (SharedDisplayMemory::attach()) and attaches to the ring with DisplayRing::attach(). The writer never waits for the
 * reader, as within one process. The reader writes only the ring's read position into the segment.
 *
 * @code
 * auto provider = std::make_shared<mne::SharedDisplayMemoryProvider>();          // service
 * auto display = std::make_shared<mne::DisplayOutput>(mne::DisplayOutput::Settings{.memory = provider});
 * // ... compile and run; publish display->ring()->memory()->name() to clients ...
 * auto memory = mne::SharedDisplayMemory::attach(segment).value();               // window process
 * auto ring = mne::DisplayRing::attach(memory).value();
 * @endcode
 */

#ifndef ENGINE_SHARED_DISPLAY_MEMORY_H
#define ENGINE_SHARED_DISPLAY_MEMORY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_error.h"
#include "engine_global.h"
#include "nodes/display_output.h"
#include <mne/base/shared_memory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The memory of a display ring in a named shared-memory segment: created by the provider of the writing process, or
 * attached by name in a reading process.
 *
 * @brief DisplayMemory in a named shared-memory segment that another process attaches to by its name.
 *
 * @snippet ex_engine_live/main.cpp engine_live_shared_display
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT SharedDisplayMemory final : public DisplayMemory
{
public:
    //=========================================================================================================
    /**
     * Creates a segment for a ring; the writer's side.
     *
     * @param[in] segment   Name of the segment (SharedMemorySegment::valid_name()).
     * @param[in] bytes     Its size.
     *
     * @return The memory, zero-filled, or Failed (the segment cannot be created).
     */
    [[nodiscard]] static EngineExpected<std::shared_ptr<SharedDisplayMemory>> create(std::string_view segment, std::size_t bytes);

    //=========================================================================================================
    /**
     * Maps the segment of a ring another process writes; the reader's side, followed by DisplayRing::attach().
     *
     * @param[in] segment   Name of the segment, e.g. from the service's stream.list.
     *
     * @return The memory, or UnknownData (no segment of this name) or Failed.
     */
    [[nodiscard]] static EngineExpected<std::shared_ptr<SharedDisplayMemory>> attach(std::string_view segment);

    /** @return The mapped bytes, aligned to the page size. */
    [[nodiscard]] std::span<std::byte> bytes() noexcept override;

    /** @return The name of the segment. */
    [[nodiscard]] std::string_view name() const noexcept override;

    /** Unmaps the segment; the creator also removes its name. */
    ~SharedDisplayMemory() override;

    SharedDisplayMemory(const SharedDisplayMemory&) = delete;
    SharedDisplayMemory& operator=(const SharedDisplayMemory&) = delete;
    SharedDisplayMemory(SharedDisplayMemory&&) = delete;
    SharedDisplayMemory& operator=(SharedDisplayMemory&&) = delete;

private:
    explicit SharedDisplayMemory(SharedMemorySegment segment) noexcept;

    SharedMemorySegment m_segment;
};

//=============================================================================================================
/**
 * Hands out display-ring memory in named shared-memory segments, so readers in other processes can attach. Segment
 * names are "<prefix>-<n>" with a number unique within the process (a name a crashed process left behind is skipped);
 * the prefix defaults to "mne<process id>" and is short, as
 * segment names must be (SharedMemorySegment::kMaxNameLength). A ring's segment name is
 * DisplayRing::memory()->name().
 *
 * @brief A DisplayMemoryProvider of named shared memory, for live views in another process.
 *
 * @snippet ex_engine_live/main.cpp engine_live_shared_display
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT SharedDisplayMemoryProvider final : public DisplayMemoryProvider
{
public:
    //=========================================================================================================
    /**
     * @param[in] prefix   First part of the segment names; empty for "mne<process id>". At most 18 characters.
     */
    explicit SharedDisplayMemoryProvider(std::string prefix = {});

    //=========================================================================================================
    /**
     * Creates a segment "<prefix>-<n>" for a ring, with the next free number.
     *
     * @param[in] name    Name of the ring, e.g. "<setup>/<node>"; not part of the segment name.
     * @param[in] bytes   Size of the block.
     *
     * @return The block, zero-filled, or Failed (the segment cannot be created).
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<DisplayMemory>> allocate(std::string_view name, std::size_t bytes) override;

    /** @return The first part of the segment names. */
    [[nodiscard]] const std::string& prefix() const noexcept;

    /** @return Segments this provider created so far. */
    [[nodiscard]] std::size_t allocated() const noexcept;

private:
    std::string m_prefix;
    std::atomic<std::size_t> m_next{0};
};

} // namespace mne

#endif // ENGINE_SHARED_DISPLAY_MEMORY_H
