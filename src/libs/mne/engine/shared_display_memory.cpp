//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shared_display_memory.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of SharedDisplayMemory and SharedDisplayMemoryProvider.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "shared_display_memory.h"
#include <mne/base/process.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Longest prefix: room for "-" and a counter of up to ten digits within SharedMemorySegment::kMaxNameLength. */
constexpr std::size_t kMaxPrefixLength = SharedMemorySegment::kMaxNameLength - 11;

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SharedDisplayMemory::SharedDisplayMemory(SharedMemorySegment segment) noexcept
: m_segment(std::move(segment))
{
}

//=============================================================================================================

SharedDisplayMemory::~SharedDisplayMemory() = default;

//=============================================================================================================

EngineExpected<std::shared_ptr<SharedDisplayMemory>> SharedDisplayMemory::create(std::string_view segment, std::size_t bytes)
{
    auto created = SharedMemorySegment::create(segment, bytes);
    if (!created) {
        return engine_error(EngineErrorCode::Failed, created.error().what());
    }
    return std::shared_ptr<SharedDisplayMemory>(new SharedDisplayMemory(std::move(*created))); // NOLINT(cppcoreguidelines-owning-memory): private constructor
}

//=============================================================================================================

EngineExpected<std::shared_ptr<SharedDisplayMemory>> SharedDisplayMemory::attach(std::string_view segment)
{
    auto opened = SharedMemorySegment::open(segment);
    if (!opened) {
        return engine_error(opened.error().code == ErrorCode::NotFound ? EngineErrorCode::UnknownData : EngineErrorCode::Failed, opened.error().what());
    }
    return std::shared_ptr<SharedDisplayMemory>(new SharedDisplayMemory(std::move(*opened))); // NOLINT(cppcoreguidelines-owning-memory): private constructor
}

//=============================================================================================================

std::span<std::byte> SharedDisplayMemory::bytes() noexcept
{
    return m_segment.bytes();
}

//=============================================================================================================

std::string_view SharedDisplayMemory::name() const noexcept
{
    return m_segment.name();
}

//=============================================================================================================

SharedDisplayMemoryProvider::SharedDisplayMemoryProvider(std::string prefix)
: m_prefix(prefix.empty() ? std::format("mne{}", current_process_id()) : std::move(prefix))
{
    if (m_prefix.size() > kMaxPrefixLength) {
        m_prefix.resize(kMaxPrefixLength);
    }
}

//=============================================================================================================

EngineExpected<std::shared_ptr<DisplayMemory>> SharedDisplayMemoryProvider::allocate(std::string_view name, std::size_t bytes)
{
    const std::string segment = std::format("{}-{}", m_prefix, m_next.fetch_add(1));
    auto memory = SharedDisplayMemory::create(segment, bytes);
    if (!memory) {
        return engine_error(memory.error().code, std::format("display ring '{}': {}", name, memory.error().message));
    }
    return std::shared_ptr<DisplayMemory>(std::move(*memory));
}

//=============================================================================================================

const std::string& SharedDisplayMemoryProvider::prefix() const noexcept
{
    return m_prefix;
}

//=============================================================================================================

std::size_t SharedDisplayMemoryProvider::allocated() const noexcept
{
    return m_next.load();
}
