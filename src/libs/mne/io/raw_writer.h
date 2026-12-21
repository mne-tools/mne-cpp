//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_writer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Interface of the raw-data writers of the file formats of mne_io (FIFF, BrainVision, EDF+/BDF+, XDF,
 *           SNIRF), and write_raw().
 *
 * @ref mne::RawWriter mirrors @ref mne::RawReader. @ref mne::RawWriter::begin "begin" writes the header of a
 * file from a populated @c mne::Info, @ref mne::RawWriter::append "append" adds a block of samples, @ref
 * mne::RawWriter::annotate "annotate" adds annotations, and @ref mne::RawWriter::finish "finish" completes the
 * file. A block is a @ref mne::RawBlockView, a non-owning channels x samples view of int16, int32, float32 or
 * float64 values with element strides, so a block of a ring buffer, an Eigen matrix or a decoded buffer is
 * written without a copy. @ref mne::RawWriter::capabilities "capabilities" says what a format keeps: several
 * streams at their own rates, its resolution or loss, whether a file cut off by a crash reads up to its last
 * block, and its size limit. A writer runs on its caller's thread; the acquisition layer (StreamRecorder of
 * mne_acq_fiff) drives it from its own writer thread.
 *
 * @ref mne::write_raw "write_raw" chooses the writer from the extension of the file name, as
 * mne.export.export_raw does (and as @ref mne::read_raw "read_raw" chooses the reader).
 */

#ifndef IO_RAW_WRITER_H
#define IO_RAW_WRITER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "io_global.h"
#include <mne/base/error.h>

#include <mne/core/annotations.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Numeric type of the values of a @ref RawBlockView, and of the samples a format stores.
 *
 * @since 3.0.0
 */
enum class RawSampleType : std::uint8_t
{
    Int16,   /**< 16-bit signed integer. */
    Int32,   /**< 32-bit signed integer. */
    Float32, /**< IEEE 754 single precision. */
    Float64  /**< IEEE 754 double precision. */
};

//=============================================================================================================
/**
 * How the values of a block relate to physical units.
 *
 * @since 3.0.0
 */
enum class RawBlockUnits : std::uint8_t
{
    Stored,  /**< value * chs[c].cal * chs[c].range of the Info given to RawWriter::begin() is in SI units, as in FIFF data buffers. */
    Physical /**< SI units (V, T, mol/l, ...), as Raw::read_raw_segment() returns them. */
};

//=============================================================================================================
/**
 * @brief Non-owning channels x samples view of the samples a @ref RawWriter appends.
 *
 * Element (c, s) is at data + c * channelStride + s * sampleStride elements, so column-major Eigen matrices
 * (channelStride 1), multiplexed buffers (sampleStride = channels) and planar buffers (channelStride = samples)
 * are all views without a copy. The view may carry the time of its first sample in the clock of its stream,
 * which the formats with time stamps (XDF) store.
 *
 * @snippet ex_acq_record/main.cpp raw_writer_usage
 *
 * @since 3.0.0
 */
class RawBlockView
{
public:
    RawBlockView() = default;

    //=========================================================================================================
    /**
     * @param[in] data            Element (0, 0).
     * @param[in] channels        Rows.
     * @param[in] samples         Columns.
     * @param[in] channelStride   Elements between consecutive channels.
     * @param[in] sampleStride    Elements between consecutive samples.
     * @param[in] units           Stored or physical values.
     */
    template<typename T>
    requires(std::is_same_v<T, std::int16_t> || std::is_same_v<T, std::int32_t> || std::is_same_v<T, float> ||
             std::is_same_v<T, double>)
        RawBlockView(const T* data, Eigen::Index channels, Eigen::Index samples, Eigen::Index channelStride,
                     Eigen::Index sampleStride, RawBlockUnits units = RawBlockUnits::Stored) noexcept
    : m_data(data)
    , m_type(type_of<T>())
    , m_units(units)
    , m_channels(channels)
    , m_samples(samples)
    , m_channelStride(channelStride)
    , m_sampleStride(sampleStride)
    {
    }

    //=========================================================================================================
    /**
     * @param[in] matrix   A channels x samples matrix with direct access (Eigen::Matrix, Map, Block).
     * @param[in] units    Stored or physical values.
     *
     * @return A view of @p matrix; it must outlive the view.
     */
    template<typename Derived>
    [[nodiscard]] static RawBlockView of(const Eigen::DenseBase<Derived>& matrix, RawBlockUnits units = RawBlockUnits::Stored) noexcept
    {
        const Derived& m = matrix.derived();
        const Eigen::Index inner = m.innerStride();
        const Eigen::Index outer = m.outerStride();
        return Derived::IsRowMajor ? RawBlockView(m.data(), m.rows(), m.cols(), outer, inner, units)
                                   : RawBlockView(m.data(), m.rows(), m.cols(), inner, outer, units);
    }

    /** @return The numeric type of the values. */
    [[nodiscard]] RawSampleType type() const noexcept
    {
        return m_type;
    }

    /** @return Stored or physical values. */
    [[nodiscard]] RawBlockUnits units() const noexcept
    {
        return m_units;
    }

    /** @return The number of channels (rows). */
    [[nodiscard]] Eigen::Index channels() const noexcept
    {
        return m_channels;
    }

    /** @return The number of samples (columns). */
    [[nodiscard]] Eigen::Index samples() const noexcept
    {
        return m_samples;
    }

    /** @return Elements between consecutive channels. */
    [[nodiscard]] Eigen::Index channel_stride() const noexcept
    {
        return m_channelStride;
    }

    /** @return Elements between consecutive samples. */
    [[nodiscard]] Eigen::Index sample_stride() const noexcept
    {
        return m_sampleStride;
    }

    /** @return The time of the first sample in seconds of its stream's clock; NaN if unknown. */
    [[nodiscard]] double time() const noexcept
    {
        return m_time;
    }

    //=========================================================================================================
    /**
     * @param[in] seconds   Time of the first sample in seconds of the stream's clock.
     *
     * @return The view with that time.
     */
    [[nodiscard]] RawBlockView with_time(double seconds) const noexcept
    {
        RawBlockView view = *this;
        view.m_time = seconds;
        return view;
    }

    //=========================================================================================================
    /**
     * @param[in] first   First sample.
     * @param[in] count   Number of samples.
     *
     * @return The samples [first, first + count) of the view (its time is not shifted).
     */
    [[nodiscard]] RawBlockView columns(Eigen::Index first, Eigen::Index count) const noexcept
    {
        RawBlockView view = *this;
        view.m_data = static_cast<const std::byte*>(m_data) + first * m_sampleStride * static_cast<Eigen::Index>(bytes());
        view.m_samples = count;
        return view;
    }

    /** @return Bytes per value. */
    [[nodiscard]] std::size_t bytes() const noexcept
    {
        return m_type == RawSampleType::Int16 ? 2U : (m_type == RawSampleType::Float64 ? 8U : 4U);
    }

    //=========================================================================================================
    /**
     * @tparam T   The value type, which must equal type().
     *
     * @return The values as an Eigen map (rows are channels).
     */
    template<typename T>
    [[nodiscard]] Eigen::Map<const Eigen::Matrix<T, Eigen::Dynamic, Eigen::Dynamic>, 0, Eigen::Stride<Eigen::Dynamic, Eigen::Dynamic>> map() const noexcept
    {
        return {static_cast<const T*>(m_data), m_channels, m_samples, Eigen::Stride<Eigen::Dynamic, Eigen::Dynamic>(m_sampleStride, m_channelStride)};
    }

    //=========================================================================================================
    /**
     * Calls @p f with the map() of the view's type, so a writer converts every type with one template.
     *
     * @param[in] f   A callable taking an Eigen map of any of the four types.
     *
     * @return What @p f returns.
     */
    template<typename F>
    decltype(auto) visit(F&& f) const
    {
        switch (m_type) {
            case RawSampleType::Int16:
                return std::forward<F>(f)(map<std::int16_t>());
            case RawSampleType::Int32:
                return std::forward<F>(f)(map<std::int32_t>());
            case RawSampleType::Float32:
                return std::forward<F>(f)(map<float>());
            case RawSampleType::Float64:
                break;
        }
        return std::forward<F>(f)(map<double>());
    }

private:
    template<typename T>
    static constexpr RawSampleType type_of() noexcept
    {
        if constexpr (std::is_same_v<T, std::int16_t>) {
            return RawSampleType::Int16;
        } else if constexpr (std::is_same_v<T, std::int32_t>) {
            return RawSampleType::Int32;
        } else if constexpr (std::is_same_v<T, float>) {
            return RawSampleType::Float32;
        } else {
            return RawSampleType::Float64;
        }
    }

    const void* m_data = nullptr;
    RawSampleType m_type = RawSampleType::Float64;
    RawBlockUnits m_units = RawBlockUnits::Stored;
    Eigen::Index m_channels = 0;
    Eigen::Index m_samples = 0;
    Eigen::Index m_channelStride = 1;
    Eigen::Index m_sampleStride = 0;
    double m_time = std::numeric_limits<double>::quiet_NaN();
};

//=============================================================================================================
/**
 * @brief What a format keeps of a recording, so a caller (a recorder, a BIDS session) chooses one by capability.
 *
 * @snippet ex_acq_record/main.cpp raw_writer_usage
 *
 * @since 3.0.0
 */
struct RawWriterCapabilities
{
    bool multiRate = false;      /**< Several streams at their own rates in one file (RawWriter::add_stream()). */
    bool crashSafe = false;      /**< A file cut off by a crash or power loss reads up to its last complete block. */
    bool lossless = false;       /**< Every sample keeps its value; otherwise resolution says what is lost. */
    bool anySampleType = false;  /**< Stores int16, int32, float32 and float64 values as they are (RawWriterOptions::sampleType), so a stream keeps its own type. */
    bool timeStamps = false;     /**< Stores the time stamps of the blocks and the clock offsets of their streams. */
    bool physicalRange = false;  /**< Stores integers scaled to each channel's physical range (RawWriterOptions::physicalRange), so values outside it saturate. */
    std::uint64_t sizeLimit = 0; /**< Largest file in bytes (the writer splits at it where the format can); 0 for none. */
    std::string resolution;      /**< The resolution of the stored samples, and what is lost. */
};

//=============================================================================================================
/**
 * @brief How a file is written; fixed at RawWriter::begin().
 *
 * @snippet ex_acq_record/main.cpp raw_writer_usage
 *
 * @since 3.0.0
 */
struct RawWriterOptions
{
    std::int64_t firstSample = 0;                         /**< Sample index of the first appended sample, counted from meas_date (FIFF first_samp); annotation onsets count from it as well. */
    RawSampleType sampleType = RawSampleType::Float32;    /**< Stored type where the format offers a choice: FIFF (all four), BrainVision (Int16 or Float32), XDF (all four). */
    double resolution = 0.0;                              /**< BrainVision Int16: physical units per bit in SI units (pybv's resolution); 0 for 0.1 uV. */
    std::vector<std::pair<double, double>> physicalRange; /**< EDF/BDF: the physical minimum and maximum of every channel in SI units; empty for the full scale of integer input, else the range of the data. */
    std::size_t bufferSamples = 0;                        /**< Most samples per append(); 0 for any. FIFF writes one data buffer per append(). */
    std::uint64_t splitBytes = 0;                         /**< Size at which a file is split, where the format splits (FIFF, at most 2 GiB); 0 for the format's limit. */
    bool bidsSplitNames = false;                          /**< FIFF: name split parts split-01, split-02 (the first renamed once the second exists), as BIDS does, instead of raw.fif, raw-1.fif. */
    bool directIo = false;                                /**< Bypass the page cache with aligned direct I/O where the format allows it (FIFF). */
    bool durable = false;                                 /**< Make every append() durable before it returns (fsync), so a crash keeps every complete block. */
};

//=============================================================================================================
/**
 * @brief Progress of a writer.
 *
 * @snippet ex_acq_record/main.cpp raw_writer_usage
 *
 * @since 3.0.0
 */
struct RawWriterStatus
{
    std::uint64_t bytes = 0;   /**< Bytes written to all files. */
    std::uint64_t samples = 0; /**< Samples per channel of stream 0 appended. */
    std::size_t files = 0;     /**< Files started (split parts, sidecar files not counted). */
    bool directIo = false;     /**< Whether the page cache is bypassed. */
};

//=============================================================================================================
/**
 * @brief Interface of the writers of raw data, one per file format; mirrors @ref RawReader.
 *
 * A writer is used once: begin(), any number of append() and annotate() calls, finish(). It owns no thread;
 * every call runs on the caller's thread, and one thread at a time may call it.
 *
 * @snippet ex_acq_record/main.cpp raw_writer_usage
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT RawWriter
{
public:
    virtual ~RawWriter() = default;

    //=========================================================================================================
    /**
     * Creates the file and writes its header.
     *
     * @param[in] path      The file (for BrainVision its header file); its directory is created if missing.
     * @param[in] info      Channels, sampling rate and measurement date of stream 0.
     * @param[in] options   Stored type, buffering, splitting, I/O mode.
     *
     * @return Nothing, or why the file cannot be written: Io, InvalidArgument (options that do not fit), or
     *         Unsupported (channels or rates the format cannot store).
     */
    [[nodiscard]] virtual Expected<void> begin(const std::filesystem::path& path, const Info& info, const RawWriterOptions& options) = 0;

    //=========================================================================================================
    /**
     * Adds a stream at its own rate, for formats with capabilities().multiRate; call after begin() and before
     * the first append().
     *
     * @param[in] info   Channels and sampling rate of the stream.
     *
     * @return The index of the stream for append(), or Unsupported.
     */
    [[nodiscard]] virtual Expected<std::size_t> add_stream(const Info& info);

    //=========================================================================================================
    /**
     * Appends samples to a stream.
     *
     * @param[in] stream   0, or an index of add_stream().
     * @param[in] block    The samples of every channel of the stream; at most RawWriterOptions::bufferSamples.
     *
     * @return Nothing, or Io, or InvalidArgument for a block of other channels.
     */
    [[nodiscard]] virtual Expected<void> append(std::size_t stream, const RawBlockView& block) = 0;

    //=========================================================================================================
    /**
     * Adds annotations, written as the format allows: at once (BrainVision markers, XDF markers, EDF+ annotations
     * of the next data record) or in finish() (FIFF).
     *
     * @param[in] annotations   Onsets in seconds from meas_date, where sample s of stream 0 lies at s / sfreq (as
     *                          Raw::annotations).
     *
     * @return Nothing, or Io.
     */
    [[nodiscard]] virtual Expected<void> annotate(std::span<const Annotation> annotations) = 0;

    //=========================================================================================================
    /**
     * Records the offset between a stream's clock and the clock of the file, for formats with time stamps (XDF
     * ClockOffset chunks); others ignore it.
     *
     * @param[in] stream           The stream.
     * @param[in] collectionTime   When the offset was measured, in seconds of the file's clock.
     * @param[in] offset           Seconds to add to the stream's time stamps.
     *
     * @return Nothing, or Io.
     */
    [[nodiscard]] virtual Expected<void> clock_offset(std::size_t stream, double collectionTime, double offset);

    //=========================================================================================================
    /**
     * Completes the file: what is written in the end (FIFF annotations, EDF record count, the SNIRF conversion)
     * and closes it. Idempotent.
     *
     * @return Nothing, or Io.
     */
    [[nodiscard]] virtual Expected<void> finish() = 0;

    /** @return What the format keeps. */
    [[nodiscard]] virtual RawWriterCapabilities capabilities() const = 0;

    /** @return Progress counters. */
    [[nodiscard]] virtual RawWriterStatus status() const = 0;

    /** @return The data files written so far, in split order (for BrainVision the header file). */
    [[nodiscard]] virtual std::vector<std::filesystem::path> files() const = 0;

    /** @return Human-readable format name (e.g. "FIFF", "BrainVision"). */
    [[nodiscard]] virtual std::string_view format_name() const = 0;

    //=========================================================================================================
    /**
     * @param[in] extension   File extension including the dot (e.g. ".fif", ".vhdr"), in any letter case.
     *
     * @return True if this writer writes files with the extension.
     */
    [[nodiscard]] virtual bool supports_extension(std::string_view extension) const = 0;

protected:
    RawWriter() = default;
};

//=============================================================================================================
/**
 * Creates the writer of a file from the extension of its name (in any letter case):
 *
 * | Extension | Writer                          |
 * |-----------|---------------------------------|
 * | .fif      | FIFFRawWriter                   |
 * | .vhdr     | BrainVisionWriter               |
 * | .edf      | EDFWriter (EDF+, 16 bit)        |
 * | .bdf      | EDFWriter (BDF+, 24 bit)        |
 * | .xdf      | XDFWriter                       |
 * | .snirf    | SNIRFWriter                     |
 *
 * @param[in] path   The file to write.
 *
 * @return The writer, or Unsupported for another extension.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT Expected<std::unique_ptr<RawWriter>> make_raw_writer(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Writes raw data in any format of make_raw_writer(), like mne.export.export_raw(path, raw): the samples in
 * physical units, read from @p raw in blocks, and its annotations.
 *
 * @param[in] path      The file to write; the format follows from its extension.
 * @param[in] raw       The raw data (its source must be readable).
 * @param[in] options   Stored type, resolution, ranges; RawWriterOptions::firstSample is raw.first_samp. An
 *                      empty RawWriterOptions::physicalRange of an EDF/BDF file is the range of each channel's data.
 *
 * @return Nothing, or why the file was not written: Unsupported for the extension or channels the format cannot
 *         store, Io.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT Expected<void> write_raw(const std::filesystem::path& path, const Raw& raw, RawWriterOptions options = {});

} // namespace mne

#endif // IO_RAW_WRITER_H
