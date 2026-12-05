//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     display_output.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    DisplayOutput: a sink that hands its input to a view on another thread through a lock-free ring.
 *
 * A live view (traces, butterfly, frames) must never slow the graph down, and the graph must never wait for the
 * view. DisplayOutput copies its input, optionally decimated and reduced to a channel subset, into a DisplayRing:
 * a single-producer, single-consumer ring of frames (one frame is the picked channels of one kept sample) with the
 * sample index of every frame. The node writes on the real-time thread without waiting; when the reader falls behind
 * and the ring is full, the frames that do not fit are dropped and counted as overruns, and the reader sees the gap
 * in the sample indices. The reader consumes frames on its own thread at its own pace.
 *
 * Shared memory. The ring keeps everything it needs in one block of bytes: a header with the shape, the sampling
 * rate and the positions (lock-free 64-bit atomics, which work across processes), then the frames, then their sample
 * indices. The block comes from a DisplayMemoryProvider; the default provider takes it from the heap. A provider
 * that maps a named shared-memory segment instead (the acquisition service, P5) lets a reader in another process
 * attach to the same ring with DisplayRing::attach() on the segment it maps by DisplayMemory::name(); DisplayOutput
 * does not change for that.
 */

#ifndef ENGINE_DISPLAY_OUTPUT_H
#define ENGINE_DISPLAY_OUTPUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_error.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * One block of bytes that holds a DisplayRing: on the heap, or a named shared-memory segment that a reader in another
 * process maps by its name. The block stays valid as long as the object lives.
 *
 * @brief Memory of a display ring, as a DisplayMemoryProvider hands it out.
 *
 * @snippet ex_engine_live/main.cpp engine_live_display
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT DisplayMemory
{
public:
    /** Releases or unmaps the block. */
    virtual ~DisplayMemory();

    /** @return The bytes, aligned to 64; their size is at least what was asked for. */
    [[nodiscard]] virtual std::span<std::byte> bytes() noexcept = 0;

    /** @return The name a reader finds the block by; empty for memory only this process sees. */
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;

    DisplayMemory(const DisplayMemory&) = delete;
    DisplayMemory& operator=(const DisplayMemory&) = delete;
    DisplayMemory(DisplayMemory&&) = delete;
    DisplayMemory& operator=(DisplayMemory&&) = delete;

protected:
    DisplayMemory() = default;
};

//=============================================================================================================
/**
 * Where a DisplayOutput takes the memory of its ring from. heap() serves this process; a provider for named shared
 * memory serves readers in other processes (the acquisition service and its window).
 *
 * @brief Allocates the memory of display rings: on the heap or, in an implementation of the service, shared.
 *
 * @snippet ex_engine_live/main.cpp engine_live_display
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT DisplayMemoryProvider
{
public:
    virtual ~DisplayMemoryProvider();

    //=========================================================================================================
    /**
     * Allocates one block; on the control path (DisplayOutput::prepare()).
     *
     * @param[in] name    Name of the block, e.g. "<setup>/<node>"; a shared-memory provider derives its segment name.
     * @param[in] bytes   Size of the block.
     *
     * @return The block, zero-filled, or why there is none (Failed).
     */
    [[nodiscard]] virtual EngineExpected<std::shared_ptr<DisplayMemory>> allocate(std::string_view name, std::size_t bytes) = 0;

    /** @return The process-wide provider of heap memory. */
    [[nodiscard]] static std::shared_ptr<DisplayMemoryProvider> heap();

    DisplayMemoryProvider(const DisplayMemoryProvider&) = delete;
    DisplayMemoryProvider& operator=(const DisplayMemoryProvider&) = delete;
    DisplayMemoryProvider(DisplayMemoryProvider&&) = delete;
    DisplayMemoryProvider& operator=(DisplayMemoryProvider&&) = delete;

protected:
    DisplayMemoryProvider() = default;
};

//=============================================================================================================
/**
 * A single-producer, single-consumer ring of frames in a DisplayMemory block. A frame is one value per channel of
 * one sample, stored channel after channel; each frame carries the index of its sample in the source stream. The
 * writer (DisplayOutput, on the real-time thread) never waits: frames that do not fit are dropped and counted
 * (overruns()). One reader at a time consumes frames (read()); it may live in another process that maps the same
 * memory (attach()).
 *
 * Layout of the block (version 1): a 256-byte header (magic "MNDR", version, channels, capacity, sampling rate, then
 * the frames written, the frames read and the frames dropped, each a 64-bit atomic on a cache line of its own), the
 * frames (capacity x channels doubles) and their sample indices (capacity 64-bit integers).
 *
 * @brief Lock-free ring of display frames with their sample indices, in memory that may be shared between processes.
 *
 * @snippet ex_engine_live/main.cpp engine_live_display
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT DisplayRing
{
public:
    //=========================================================================================================
    /**
     * @param[in] channels   Values per frame.
     * @param[in] capacity   Frames.
     *
     * @return Bytes a block for such a ring needs.
     */
    [[nodiscard]] static std::size_t bytes_for(Eigen::Index channels, Eigen::Index capacity) noexcept;

    //=========================================================================================================
    /**
     * Lays out an empty ring in a block; the writer's side.
     *
     * @param[in] memory     The block, at least bytes_for(channels, capacity) bytes.
     * @param[in] channels   Values per frame, at least one.
     * @param[in] capacity   Frames, at least one.
     * @param[in] sfreq      Frames per second (the sampling rate after decimation).
     *
     * @return The ring, or InvalidParameter (a shape that does not fit the block).
     */
    [[nodiscard]] static EngineExpected<std::shared_ptr<DisplayRing>> create(std::shared_ptr<DisplayMemory> memory, Eigen::Index channels,
                                                                             Eigen::Index capacity, double sfreq);

    //=========================================================================================================
    /**
     * Attaches to a ring another object, possibly in another process, laid out in the block; the reader's side.
     *
     * @param[in] memory   The block.
     *
     * @return The ring, or InvalidParameter (no ring of this version, or one larger than the block).
     */
    [[nodiscard]] static EngineExpected<std::shared_ptr<DisplayRing>> attach(std::shared_ptr<DisplayMemory> memory);

    //=========================================================================================================
    /**
     * Writer: appends every @p decimation -th sample of a block (those whose index in the source stream is a multiple
     * of it), with the rows @p rows (all if empty). Never waits and allocates nothing; frames that do not fit are
     * dropped and counted.
     *
     * @param[in] block        The block.
     * @param[in] rows         Rows of the block, one per channel of the ring; empty for the first channels() rows.
     * @param[in] decimation   Keep one sample in this many, at least one.
     *
     * @return Frames written.
     */
    Eigen::Index write(const BlockView& block, std::span<const int> rows, Eigen::Index decimation) noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Reader: takes up to @p max_frames of the oldest frames.
     *
     * @param[out] data         Receives channels() x frames values, frame after frame (column major).
     * @param[out] samples      Receives the sample index of each frame.
     * @param[in]  max_frames   Most frames to take; @p data must hold max_frames x channels() values.
     *
     * @return Frames taken; 0 if there are none.
     */
    Eigen::Index read(double* data, std::uint64_t* samples, Eigen::Index max_frames) noexcept;

    //=========================================================================================================
    /**
     * Reader: takes every frame there is, up to @p max_frames, into matrices it sizes.
     *
     * @param[out] data         Receives channels() x frames.
     * @param[out] samples      Receives the sample index of each frame.
     * @param[in]  max_frames   Most frames to take; 0 for all there are.
     *
     * @return Frames taken.
     */
    Eigen::Index read(Eigen::MatrixXd& data, std::vector<std::uint64_t>& samples, Eigen::Index max_frames = 0);

    /** @return Frames the reader may take now. */
    [[nodiscard]] Eigen::Index available() const noexcept;

    /** @return Values per frame. */
    [[nodiscard]] Eigen::Index channels() const noexcept;

    /** @return Frames the ring holds. */
    [[nodiscard]] Eigen::Index capacity() const noexcept;

    /** @return Frames per second. */
    [[nodiscard]] double sfreq() const noexcept;

    /** @return Frames written since the ring was created. */
    [[nodiscard]] std::uint64_t written() const noexcept;

    /** @return Frames dropped because the ring was full. */
    [[nodiscard]] std::uint64_t overruns() const noexcept;

    /** @return The memory the ring lives in, e.g. to pass its name() to a reader in another process. */
    [[nodiscard]] const std::shared_ptr<DisplayMemory>& memory() const noexcept;

private:
    struct Header;

    DisplayRing(std::shared_ptr<DisplayMemory> memory, Header* header);

    std::shared_ptr<DisplayMemory> m_memory;
    Header* m_header = nullptr;
    double* m_frames = nullptr;
    std::uint64_t* m_samples = nullptr;
    Eigen::Index m_channels = 0;
    Eigen::Index m_capacity = 0;
};

//=============================================================================================================
/**
 * A sink for live views: copies its input, decimated and reduced to a channel subset if asked, into a DisplayRing
 * that a view reads on another thread (ring()). It never blocks the graph: when the view falls behind, frames are
 * dropped and counted (overruns()). It delivers nothing to a person (PersonOutput::None).
 *
 * @brief Sink that feeds a view on another thread through a lock-free ring, decimated and picked.
 *
 * @snippet ex_engine_live/main.cpp engine_live_display
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT DisplayOutput : public Node
{
public:
    /** @brief Decimation, channels, ring length and memory. */
    struct Settings
    {
        Eigen::Index decimation = 1;                     /**< Keep one sample in this many, at least one. */
        std::vector<int> picks{};                        /**< Rows of the input; empty for all. */
        double seconds = 10.0;                           /**< Length of the ring in seconds of the decimated signal. */
        std::string name{};                              /**< Name of the memory block, e.g. "<setup>/<node>". */
        std::shared_ptr<DisplayMemoryProvider> memory{}; /**< Where the ring lives; null for the heap. */
    };

    //=========================================================================================================
    /**
     * @param[in] settings   Decimation, channels, ring length and memory.
     */
    explicit DisplayOutput(Settings settings);

    /** @return Type "display_output", input "in", no output, allocation-free, no output to a person. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Allocates the ring for the picked channels and the decimated rate.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch (not one input), InvalidParameter (a pick out of range, a decimation below
     *         one, no sampling rate) or the provider's error.
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Writes the block's kept samples into the ring; never waits.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Keeps the ring and what it holds; the reader decides what to show of a new stream. */
    void reset() noexcept override;

    /** @return The ring a view reads from; null before prepare(). A new prepare() makes a new ring. */
    [[nodiscard]] std::shared_ptr<DisplayRing> ring() const;

    /** @return Frames dropped because the view fell behind; 0 before prepare(). */
    [[nodiscard]] std::uint64_t overruns() const noexcept;

    /** @return The settings. */
    [[nodiscard]] const Settings& settings() const;

    //=========================================================================================================
    /**
     * @return The live parameters decimation and seconds, both by restart (a new ring); the descriptions NodeRegistry
     *         gives for "display_output".
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   "decimation" or "seconds".
     *
     * @return Its value, or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * @param[in] id      "decimation" or "seconds".
     * @param[in] value   The new value.
     *
     * @return A new node with the new ring settings and the same picks, name and memory, or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<Node>> replacement(std::string_view id, const NodeParameterValue& value) const override;

private:
    Settings m_settings;
    std::vector<int> m_rows;
    std::shared_ptr<DisplayRing> m_ring;
};

} // namespace mne

#endif // ENGINE_DISPLAY_OUTPUT_H
