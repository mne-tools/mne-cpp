//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     dlpack_export_probe.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    C entry points that export a known view through DLPack, for a NumPy consumer loaded with ctypes.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/dlpack_export.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstring>
#include <optional>
#include <string>

#if defined(_WIN32)
#define PROBE_EXPORT extern "C" __declspec(dllexport)
#else
#define PROBE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

using namespace mne;

namespace
{
std::optional<StreamWriter> g_writer;
std::optional<StreamReader> g_reader;
SampleBlock g_view;

/** Raw value of channel c at sample s; the Python side computes the same. */
double value(std::uint64_t s, std::size_t c)
{
    return static_cast<double>(s) * 16.0 + static_cast<double>(c) - 100.0;
}
} // namespace

/**
 * Commits @p samples samples of @p channels channels in @p format (a SampleFormat value) and @p planar
 * layout, acquires them and returns the view as a DLPack tensor (nullptr on error). Holds the view until
 * dlpack_export_probe_release().
 */
PROBE_EXPORT DLManagedTensorVersioned* dlpack_export_probe_export(int format, int planar, int channels, int samples)
{
    StreamInfo info;
    info.name = "probe";
    info.format = static_cast<SampleFormat>(format);
    info.layout = planar != 0 ? SampleLayout::Planar : SampleLayout::Interleaved;
    info.sfreq = 1000.0;
    for (int c = 0; c < channels; ++c) {
        StreamChannelInfo ch;
        ch.name = "ch" + std::to_string(c);
        info.channels.push_back(ch);
    }
    SampleStreamOptions options;
    options.capacitySamples = 1024;
    options.lockMemory = false;
    auto writer = StreamWriter::create(info, options);
    if (!writer) {
        return nullptr;
    }
    g_writer.emplace(std::move(*writer));
    auto reader = g_writer->stream().reader(StreamReader::ReadMode::Lossless);
    if (!reader) {
        return nullptr;
    }
    g_reader.emplace(std::move(*reader));
    auto out = g_writer->beginWrite(static_cast<std::size_t>(samples));
    if (!out) {
        return nullptr;
    }
    const std::size_t bytes = bytes_per_sample(info.format);
    for (std::size_t p = 0; p < out->partCount(); ++p) {
        const SampleBlockWritePart& part = out->part(p);
        for (std::size_t s = 0; s < part.samples; ++s) {
            for (std::size_t c = 0; c < static_cast<std::size_t>(channels); ++c) {
                const double v = value(s, c);
                if (info.format == SampleFormat::Int16) {
                    const auto x = static_cast<std::int16_t>(v);
                    std::memcpy(part.at(c, s), &x, bytes);
                } else if (info.format == SampleFormat::Int32) {
                    const auto x = static_cast<std::int32_t>(v);
                    std::memcpy(part.at(c, s), &x, bytes);
                } else if (info.format == SampleFormat::Float32) {
                    const auto x = static_cast<float>(v);
                    std::memcpy(part.at(c, s), &x, bytes);
                } else if (info.format == SampleFormat::Float64) {
                    std::memcpy(part.at(c, s), &v, bytes);
                } else {
                    const float x[2] = {static_cast<float>(v), static_cast<float>(-v)};
                    std::memcpy(part.at(c, s), x, bytes);
                }
            }
        }
    }
    g_writer->commit(static_cast<std::size_t>(samples));
    auto view = g_reader->acquire(static_cast<std::size_t>(samples), std::chrono::nanoseconds(0));
    if (!view) {
        return nullptr;
    }
    g_view = *view;
    auto tensor = to_dlpack(g_view);
    return tensor ? *tensor : nullptr;
}

/** Releases the held view; @return 0 on success. */
PROBE_EXPORT int dlpack_export_probe_release()
{
    const int result = g_reader && g_reader->release(g_view).ok() ? 0 : 1;
    g_reader.reset();
    g_writer.reset();
    return result;
}
