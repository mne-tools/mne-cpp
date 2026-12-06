//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shared_memory.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SharedMemorySegment: a block of memory that another process maps by its name.
 *
 * One process creates a segment under a short name (create()); others map the same bytes by that name (open()).
 * POSIX systems use shm_open() and mmap(), Windows a named file mapping in the session namespace ("Local\").
 * The creator owns the name: when it releases the segment, the name is removed, while processes that have mapped
 * the segment keep their mapping until they release it. WebAssembly has no shared memory between processes;
 * create() and open() report Unsupported there.
 *
 * Names are short because macOS limits them to 31 characters: letters, digits, '.', '_' and '-', at most
 * SharedMemorySegment::kMaxNameLength of them.
 */

#ifndef BASE_SHARED_MEMORY_H
#define BASE_SHARED_MEMORY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "base_global.h"
#include "error.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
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
 * A named block of memory shared between processes; move-only. The creator's object owns the name and removes it
 * on destruction; an opened segment only unmaps. The bytes are zero-filled when created and aligned to the page
 * size.
 *
 * @brief Named shared memory: create under a name in one process, open by the name in another.
 *
 * @snippet ex_base/main.cpp shared_memory_usage
 *
 * @since 3.0.0
 */
class BASESHARED_EXPORT SharedMemorySegment
{
public:
    /** Longest name: macOS allows 31 characters with the leading slash and leaves one to spare. */
    static constexpr std::size_t kMaxNameLength = 29;

    /** An empty segment that maps nothing. */
    SharedMemorySegment() noexcept = default;

    /** Unmaps the memory; the creator also removes the name. */
    ~SharedMemorySegment();

    SharedMemorySegment(SharedMemorySegment&& other) noexcept;
    SharedMemorySegment& operator=(SharedMemorySegment&& other) noexcept;
    SharedMemorySegment(const SharedMemorySegment&) = delete;
    SharedMemorySegment& operator=(const SharedMemorySegment&) = delete;

    //=========================================================================================================
    /**
     * Creates a segment and maps it.
     *
     * @param[in] name    Its name (valid_name()); no segment of this name may exist.
     * @param[in] bytes   Its size, at least one byte.
     *
     * @return The segment, zero-filled, or Format (an invalid name or size), Io (the name is taken or the system
     *         refuses) or Unsupported (WebAssembly).
     */
    [[nodiscard]] static Expected<SharedMemorySegment> create(std::string_view name, std::size_t bytes);

    //=========================================================================================================
    /**
     * Maps a segment another process created, readable and writable.
     *
     * @param[in] name   Its name.
     *
     * @return The segment, or Format (an invalid name), NotFound (no segment of this name), Io or Unsupported.
     */
    [[nodiscard]] static Expected<SharedMemorySegment> open(std::string_view name);

    //=========================================================================================================
    /**
     * @param[in] name   A name.
     *
     * @return Whether it is a valid segment name: 1 to kMaxNameLength letters, digits, '.', '_' or '-'.
     */
    [[nodiscard]] static bool valid_name(std::string_view name) noexcept;

    /** @return The mapped bytes; empty for an empty segment. */
    [[nodiscard]] std::span<std::byte> bytes() noexcept;

    /** @return The mapped bytes; empty for an empty segment. */
    [[nodiscard]] std::span<const std::byte> bytes() const noexcept;

    /** @return Its name; empty for an empty segment. */
    [[nodiscard]] const std::string& name() const noexcept;

    /** @return Whether this object created the segment and removes its name. */
    [[nodiscard]] bool owner() const noexcept;

    /** @return Whether it maps memory. */
    [[nodiscard]] bool valid() const noexcept;

private:
    void release() noexcept;

    std::string m_name;
    std::byte* m_data = nullptr;
    std::size_t m_size = 0;
    void* m_handle = nullptr; /**< Windows: the file mapping. */
    bool m_owner = false;
};

} // namespace mne

#endif // BASE_SHARED_MEMORY_H
