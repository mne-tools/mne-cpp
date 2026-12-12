//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     golden.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Compares rendered SVG documents and images with golden files committed next to a test.
 *
 * An SVG must match its golden file byte for byte. An image may differ by a few levels in a few pixels, which
 * floating-point differences between platforms cause at anti-aliased edges. With the environment variable
 * MNE_UPDATE_GOLDEN=1 the comparisons write the current output as the new golden files instead:
 *
 * @code
 * MNE_VERIFY2(golden::matches_svg(mne::viz::to_svg(list), GOLDEN_DIR "/plot.svg"), golden::last_message());
 * @endcode
 */

#ifndef MNE_TESTFRAMES_GOLDEN_H
#define MNE_TESTFRAMES_GOLDEN_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/byte_stream.h>
#include <mne/base/raster_image.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>
#include <vector>

namespace golden
{

/** @return Whether the golden files are rewritten instead of compared (MNE_UPDATE_GOLDEN=1). */
inline bool updating()
{
    const char* value = std::getenv("MNE_UPDATE_GOLDEN");
    return value && std::strcmp(value, "1") == 0;
}

/** @return The explanation of the last failed comparison. */
inline std::string& last_message()
{
    static std::string message;
    return message;
}

inline bool write_file(const std::string& path, std::string_view data)
{
    if (!mne::write_text_file(mne::path_from_utf8(path), data)) {
        last_message() = "cannot write " + path;
        return false;
    }
    return true;
}

/**
 * @param[in] svg    Rendered document.
 * @param[in] path   Golden file.
 *
 * @return Whether @p svg equals the golden file (always true while updating).
 */
inline bool matches_svg(const std::string& svg, const std::string& path)
{
    if (updating()) {
        return write_file(path, svg);
    }
    const mne::Expected<std::string> file = mne::read_text_file(mne::path_from_utf8(path));
    if (!file) {
        last_message() = "missing golden file " + path + " (run with MNE_UPDATE_GOLDEN=1)";
        return false;
    }
    const std::string& expected = *file;
    if (expected == svg) {
        return true;
    }
    std::size_t at = 0;
    while (at < expected.size() && at < svg.size() && expected[at] == svg[at]) {
        ++at;
    }
    const std::size_t from = at > 60 ? at - 60 : 0;
    last_message() = std::format("{} differs at byte {}\n expected: {}\n actual:   {}", path, at, expected.substr(std::min(from, expected.size()), 160),
                                 svg.substr(std::min(from, svg.size()), 160));
    return false;
}

/**
 * @param[in] image       Rendered image.
 * @param[in] path        Golden PNG file.
 * @param[in] tolerance   Largest allowed difference of a colour channel.
 * @param[in] fraction    Largest allowed fraction of pixels beyond the tolerance.
 *
 * @return Whether @p image matches the golden file (always true while updating).
 */
inline bool matches_png(const mne::RasterImage& image, const std::string& path, int tolerance = 8, double fraction = 0.002)
{
    if (updating()) {
        const std::vector<std::uint8_t> png = image.encode_png();
        return write_file(path, std::string_view(reinterpret_cast<const char*>(png.data()), png.size()));
    }
    const mne::Expected<mne::RasterImage> expected = mne::RasterImage::load_png(mne::path_from_utf8(path));
    if (!expected) {
        last_message() = "missing golden file " + path + " (run with MNE_UPDATE_GOLDEN=1)";
        return false;
    }
    if (expected->width() != image.width() || expected->height() != image.height()) {
        last_message() = std::format("{}: size {}x{}, golden {}x{}", path, image.width(), image.height(), expected->width(), expected->height());
        return false;
    }
    long long beyond = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const mne::RGB e = expected->pixel(x, y);
            const mne::RGB a = image.pixel(x, y);
            const int diff = std::max({std::abs(e.r - a.r), std::abs(e.g - a.g), std::abs(e.b - a.b)});
            beyond += diff > tolerance ? 1 : 0;
        }
    }
    const long long allowed = static_cast<long long>(fraction * image.width() * image.height());
    if (beyond > allowed) {
        last_message() = std::format("{}: {} pixels differ by more than {} (allowed {})", path, beyond, tolerance, allowed);
        return false;
    }
    return true;
}

} // namespace golden

#endif // MNE_TESTFRAMES_GOLDEN_H
