//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     display_output.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    DisplayOutput, DisplayRing and the heap DisplayMemoryProvider definitions.
 *
 * The ring is Lamport's single-producer, single-consumer queue on two monotonic 64-bit counters in the header: the
 * writer owns "written" and publishes frames by storing it with release order after writing them; the reader owns
 * "read" and frees frames by storing it with release order after copying them. Both are plain lock-free atomics,
 * so the same code works in two processes that map one block.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "display_output.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <new>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::uint32_t kRingMagic = 0x52444E4DU; // "MNDR" in little-endian byte order
constexpr std::uint32_t kRingVersion = 1;
constexpr std::size_t kAlignment = 64;

static_assert(std::atomic<std::uint64_t>::is_always_lock_free, "the display ring needs lock-free 64-bit atomics to work across processes");

/** Heap memory of one ring, aligned to a cache line. */
class HeapDisplayMemory final : public DisplayMemory
{
public:
    explicit HeapDisplayMemory(std::size_t bytes)
    : m_bytes(static_cast<std::byte*>(::operator new(bytes, std::align_val_t{kAlignment})))
    , m_size(bytes)
    {
        std::memset(m_bytes, 0, bytes);
    }

    ~HeapDisplayMemory() override
    {
        ::operator delete(m_bytes, std::align_val_t{kAlignment});
    }

    HeapDisplayMemory(const HeapDisplayMemory&) = delete;
    HeapDisplayMemory& operator=(const HeapDisplayMemory&) = delete;
    HeapDisplayMemory(HeapDisplayMemory&&) = delete;
    HeapDisplayMemory& operator=(HeapDisplayMemory&&) = delete;

    std::span<std::byte> bytes() noexcept override
    {
        return {m_bytes, m_size};
    }

    std::string_view name() const noexcept override
    {
        return {};
    }

private:
    std::byte* m_bytes;
    std::size_t m_size;
};

class HeapDisplayMemoryProvider final : public DisplayMemoryProvider
{
public:
    EngineExpected<std::shared_ptr<DisplayMemory>> allocate(std::string_view /*name*/, std::size_t bytes) override
    {
        return std::shared_ptr<DisplayMemory>(std::make_shared<HeapDisplayMemory>(std::max<std::size_t>(bytes, kAlignment)));
    }
};

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS DisplayMemory, DisplayMemoryProvider
//=============================================================================================================

DisplayMemory::~DisplayMemory() = default;

//=============================================================================================================

DisplayMemoryProvider::~DisplayMemoryProvider() = default;

//=============================================================================================================

std::shared_ptr<DisplayMemoryProvider> DisplayMemoryProvider::heap()
{
    static const std::shared_ptr<DisplayMemoryProvider> provider = std::make_shared<HeapDisplayMemoryProvider>();
    return provider;
}

//=============================================================================================================
// DEFINE MEMBER METHODS DisplayRing
//=============================================================================================================

/** The header at the start of the block; 256 bytes, the counters on cache lines of their own. */
struct DisplayRing::Header
{
    std::uint32_t magic = kRingMagic;
    std::uint32_t version = kRingVersion;
    std::uint64_t channels = 0;
    std::uint64_t capacity = 0;
    double sfreq = 0.0;
    alignas(64) std::atomic<std::uint64_t> written{0};
    alignas(64) std::atomic<std::uint64_t> read{0};
    alignas(64) std::atomic<std::uint64_t> overruns{0};
};

//=============================================================================================================

DisplayRing::DisplayRing(std::shared_ptr<DisplayMemory> memory, Header* header)
: m_memory(std::move(memory))
, m_header(header)
, m_channels(static_cast<Index>(header->channels))
, m_capacity(static_cast<Index>(header->capacity))
{
    std::byte* base = m_memory->bytes().data();
    m_frames = reinterpret_cast<double*>(base + sizeof(Header));                                                                              // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the layout of the block
    m_samples = reinterpret_cast<std::uint64_t*>(base + sizeof(Header) + static_cast<std::size_t>(m_channels * m_capacity) * sizeof(double)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): as above
}

//=============================================================================================================

std::size_t DisplayRing::bytes_for(Index channels, Index capacity) noexcept
{
    static_assert(sizeof(Header) == 256, "the header of a display ring is 256 bytes in every process");
    const auto frames = static_cast<std::size_t>(std::max<Index>(capacity, 0));
    return sizeof(Header) + frames * static_cast<std::size_t>(std::max<Index>(channels, 0)) * sizeof(double) + frames * sizeof(std::uint64_t);
}

//=============================================================================================================

EngineExpected<std::shared_ptr<DisplayRing>> DisplayRing::create(std::shared_ptr<DisplayMemory> memory, Index channels, Index capacity, double sfreq)
{
    if (!memory || channels < 1 || capacity < 1 || memory->bytes().size() < bytes_for(channels, capacity) ||
        reinterpret_cast<std::uintptr_t>(memory->bytes().data()) % kAlignment != 0) { // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): checks the alignment
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a display ring of {} channels and {} frames does not fit its memory", channels, capacity));
    }
    auto* header = std::construct_at(reinterpret_cast<Header*>(memory->bytes().data())); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the header lives in the block
    header->channels = static_cast<std::uint64_t>(channels);
    header->capacity = static_cast<std::uint64_t>(capacity);
    header->sfreq = sfreq;
    return std::shared_ptr<DisplayRing>(new DisplayRing(std::move(memory), header));
}

//=============================================================================================================

EngineExpected<std::shared_ptr<DisplayRing>> DisplayRing::attach(std::shared_ptr<DisplayMemory> memory)
{
    if (!memory || memory->bytes().size() < sizeof(Header)) {
        return engine_error(EngineErrorCode::InvalidParameter, "the memory holds no display ring");
    }
    auto* header = reinterpret_cast<Header*>(memory->bytes().data()); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the header another object laid out
    if (header->magic != kRingMagic || header->version != kRingVersion || header->channels == 0 || header->capacity == 0 ||
        header->channels > std::numeric_limits<std::uint32_t>::max() || header->capacity > std::numeric_limits<std::uint32_t>::max() ||
        memory->bytes().size() < bytes_for(static_cast<Index>(header->channels), static_cast<Index>(header->capacity))) {
        return engine_error(EngineErrorCode::InvalidParameter, "the memory holds no display ring of version 1");
    }
    return std::shared_ptr<DisplayRing>(new DisplayRing(std::move(memory), header));
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
Index DisplayRing::write(const BlockView& block, std::span<const int> rows, Index decimation) noexcept MNE_NONBLOCKING
{
    // The block's samples are read through its contiguous column-major memory; nothing is allocated
    const Index step = std::max<Index>(decimation, 1);
    const std::uint64_t first = block.first_sample();
    const std::uint64_t end = first + static_cast<std::uint64_t>(std::max<Index>(block.samples(), 0));
    const auto stride = static_cast<std::uint64_t>(step);
    const std::uint64_t written = m_header->written.load(std::memory_order_relaxed);
    const std::uint64_t taken = m_header->read.load(std::memory_order_acquire);
    auto room = static_cast<std::uint64_t>(m_capacity) - (written - taken);
    const double* data = block.data().data();
    const Index rowsIn = block.channels();
    Index wrote = 0;
    std::uint64_t dropped = 0;
    for (std::uint64_t sample = (first + stride - 1) / stride * stride; sample < end; sample += stride) {
        if (room == 0) {
            ++dropped;
            continue;
        }
        const auto slot = static_cast<Index>((written + static_cast<std::uint64_t>(wrote)) % static_cast<std::uint64_t>(m_capacity));
        const double* column = data + static_cast<Index>(sample - first) * rowsIn;
        double* frame = m_frames + slot * m_channels;
        for (Index c = 0; c < m_channels; ++c) {
            const Index row = rows.empty() ? c : rows[static_cast<std::size_t>(c)];
            frame[c] = row < rowsIn ? column[row] : 0.0;
        }
        m_samples[slot] = sample;
        ++wrote;
        --room;
    }
    if (wrote > 0) {
        m_header->written.store(written + static_cast<std::uint64_t>(wrote), std::memory_order_release);
    }
    if (dropped > 0) {
        m_header->overruns.fetch_add(dropped, std::memory_order_relaxed);
    }
    return wrote;
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

Index DisplayRing::read(double* data, std::uint64_t* samples, Index max_frames) noexcept
{
    const std::uint64_t written = m_header->written.load(std::memory_order_acquire);
    const std::uint64_t taken = m_header->read.load(std::memory_order_relaxed);
    const auto frames = static_cast<Index>(std::min<std::uint64_t>(written - taken, static_cast<std::uint64_t>(std::max<Index>(max_frames, 0))));
    for (Index k = 0; k < frames; ++k) {
        const auto slot = static_cast<Index>((taken + static_cast<std::uint64_t>(k)) % static_cast<std::uint64_t>(m_capacity));
        std::memcpy(data + k * m_channels, m_frames + slot * m_channels, static_cast<std::size_t>(m_channels) * sizeof(double));
        samples[k] = m_samples[slot];
    }
    m_header->read.store(taken + static_cast<std::uint64_t>(frames), std::memory_order_release);
    return frames;
}

//=============================================================================================================

Index DisplayRing::read(MatrixXd& data, std::vector<std::uint64_t>& samples, Index max_frames)
{
    const Index ready = available();
    const Index frames = max_frames > 0 ? std::min(ready, max_frames) : ready;
    data.resize(m_channels, frames);
    samples.resize(static_cast<std::size_t>(frames));
    return frames == 0 ? 0 : read(data.data(), samples.data(), frames);
}

//=============================================================================================================

Index DisplayRing::available() const noexcept
{
    return static_cast<Index>(m_header->written.load(std::memory_order_acquire) - m_header->read.load(std::memory_order_relaxed));
}

//=============================================================================================================

Index DisplayRing::channels() const noexcept
{
    return m_channels;
}

//=============================================================================================================

Index DisplayRing::capacity() const noexcept
{
    return m_capacity;
}

//=============================================================================================================

double DisplayRing::sfreq() const noexcept
{
    return m_header->sfreq;
}

//=============================================================================================================

std::uint64_t DisplayRing::written() const noexcept
{
    return m_header->written.load(std::memory_order_acquire);
}

//=============================================================================================================

std::uint64_t DisplayRing::overruns() const noexcept
{
    return m_header->overruns.load(std::memory_order_relaxed);
}

//=============================================================================================================

const std::shared_ptr<DisplayMemory>& DisplayRing::memory() const noexcept
{
    return m_memory;
}

//=============================================================================================================
// DEFINE MEMBER METHODS DisplayOutput
//=============================================================================================================

DisplayOutput::DisplayOutput(Settings settings)
: m_settings(std::move(settings))
{
}

//=============================================================================================================

NodeSpec DisplayOutput::spec() const
{
    return {.type = "display_output",
            .inputs = {"in"},
            .outputs = {},
            .delay = 0,
            .allocation_free = true,
            .model = false,
            .confidence = {},
            .person_output = PersonOutput::None};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> DisplayOutput::prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a display output has one input, not {}", inputs.size()));
    }
    const SignalInfo& in = inputs.front();
    if (m_settings.decimation < 1 || !(in.sfreq > 0.0) || !(m_settings.seconds > 0.0)) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a display output needs a decimation of at least one ({}), a sampling rate ({} Hz) and a "
                                                                           "positive length ({} s)",
                                                                           m_settings.decimation, in.sfreq, m_settings.seconds));
    }
    for (const int pick : m_settings.picks) {
        if (pick < 0 || pick >= in.channels) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("pick {} is not one of {} channels", pick, in.channels));
        }
    }
    const Index channels = m_settings.picks.empty() ? in.channels : std::ssize(m_settings.picks);
    if (channels < 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, "a display output needs at least one channel");
    }
    const double sfreq = in.sfreq / static_cast<double>(m_settings.decimation);
    const Index capacity = std::max<Index>(1, static_cast<Index>(std::llround(m_settings.seconds * sfreq)));
    const std::shared_ptr<DisplayMemoryProvider> provider = m_settings.memory ? m_settings.memory : DisplayMemoryProvider::heap();
    auto memory = provider->allocate(m_settings.name, DisplayRing::bytes_for(channels, capacity));
    if (!memory) {
        return std::unexpected(memory.error());
    }
    auto ring = DisplayRing::create(std::move(*memory), channels, capacity, sfreq);
    if (!ring) {
        return std::unexpected(ring.error());
    }
    m_rows = m_settings.picks;
    m_ring = std::move(*ring);
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult DisplayOutput::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (!m_ring) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    static_cast<void>(m_ring->write(inputs.front(), m_rows, m_settings.decimation));
    return {};
}

//=============================================================================================================

void DisplayOutput::reset() noexcept
{
}

//=============================================================================================================

std::shared_ptr<DisplayRing> DisplayOutput::ring() const
{
    return m_ring;
}

//=============================================================================================================

std::uint64_t DisplayOutput::overruns() const noexcept
{
    return m_ring ? m_ring->overruns() : 0;
}

//=============================================================================================================

const DisplayOutput::Settings& DisplayOutput::settings() const
{
    return m_settings;
}

//=============================================================================================================

std::vector<NodeParameterInfo> DisplayOutput::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(2);
    infos.push_back({.id = "decimation",
                     .label = "Decimation",
                     .group = "Display",
                     .description = "Keep one sample in this many for the view.",
                     .type = NodeParameterType::Int,
                     .minimum = 1.0,
                     .maximum = 1000.0,
                     .step = 1.0,
                     .default_value = std::int64_t{1},
                     .apply = ParameterApply::Restart});
    infos.push_back({.id = "seconds",
                     .label = "Ring length",
                     .group = "Display",
                     .description = "Seconds of the decimated signal the ring holds for a view that falls behind.",
                     .type = NodeParameterType::Double,
                     .unit = "s",
                     .minimum = 0.01,
                     .maximum = 3600.0,
                     .step = 1.0,
                     .default_value = 10.0,
                     .apply = ParameterApply::Restart});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> DisplayOutput::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> DisplayOutput::parameter(std::string_view id) const
{
    if (id == "decimation") {
        return NodeParameterValue(static_cast<std::int64_t>(m_settings.decimation));
    }
    if (id == "seconds") {
        return NodeParameterValue(m_settings.seconds);
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a display output has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::shared_ptr<Node>> DisplayOutput::replacement(std::string_view id, const NodeParameterValue& value) const
{
    Settings settings = m_settings;
    if (id == "decimation") {
        settings.decimation = static_cast<Index>(std::get<std::int64_t>(value));
    } else if (id == "seconds") {
        settings.seconds = std::get<double>(value);
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a display output has no parameter '{}'", id));
    }
    return std::shared_ptr<Node>(std::make_shared<DisplayOutput>(std::move(settings)));
}
