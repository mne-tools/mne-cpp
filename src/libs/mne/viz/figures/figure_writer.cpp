//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     figure_writer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    FigureWriter class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "figure_writer.h"
#include "font_library.h"
#include "raster_renderer.h"
#include "svg_renderer.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <format>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

// The figure number of the process, shared by every writer of figures
std::atomic<int> figureCount{0};

std::string safe_stem(const std::string& name)
{
    std::string stem;
    stem.reserve(name.size());
    for (const char c : name) {
        const bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (safe) {
            stem += c;
        } else if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) {
            stem += '_'; // one '_' per character, not per UTF-8 byte
        }
    }
    return stem;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::filesystem::path FigureWriter::directory()
{
    const char* dir = std::getenv("MNE_CPP_FIGURE_DIR");
    return (dir && *dir) ? mne::path_from_utf8(dir) : std::filesystem::path();
}

//=============================================================================================================

bool FigureWriter::enabled()
{
    return !directory().empty();
}

//=============================================================================================================

std::filesystem::path FigureWriter::next_path(const std::string& name)
{
    const std::filesystem::path dir = directory();
    if (dir.empty()) {
        return {};
    }
    return dir / mne::path_from_utf8(std::format("{:02}_{}.png", figureCount.fetch_add(1) + 1, safe_stem(name)));
}

//=============================================================================================================

std::filesystem::path FigureWriter::save(const RasterImage& image, const std::string& name, const std::string& caption)
{
    const std::filesystem::path dir = directory();
    std::error_code error;
    if (dir.empty() || image.width() == 0 || image.height() == 0 || (std::filesystem::create_directories(dir, error), error)) {
        return {};
    }
    const std::filesystem::path path = next_path(name);
    return image.save_png(path, {{"Description", caption}}) ? path : std::filesystem::path();
}

//=============================================================================================================

std::filesystem::path FigureWriter::save(const Image& image, const std::string& name, const std::string& caption)
{
    if (!enabled()) {
        return {};
    }
    RasterImage rgb(image.width, image.height, RGB{255, 255, 255});
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            rgb.blend_pixel(x, y, RGB{c.r, c.g, c.b}, c.a);
        }
    }
    return save(rgb, name, caption);
}

//=============================================================================================================

std::filesystem::path FigureWriter::save(const DisplayList& figure, const std::string& name, const std::string& caption, double scale)
{
    if (!enabled()) {
        return {};
    }
    const std::shared_ptr<const FontLibrary> fonts = FontLibrary::shared();
    RasterOptions options;
    options.scale = scale;
    options.fonts = fonts.get();
    return save(to_raster(figure, options), name, caption);
}

//=============================================================================================================

mne::Expected<void> FigureWriter::write(const DisplayList& figure, const std::filesystem::path& path, double scale)
{
    std::string extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (extension == ".svg") {
        return write_svg(figure, path);
    }
    if (extension == ".png") {
        const std::shared_ptr<const FontLibrary> fonts = FontLibrary::shared();
        RasterOptions options;
        options.scale = scale;
        options.fonts = fonts.get();
        return to_raster(figure, options).save_png(path);
    }
    return fail(ErrorCode::Unsupported, "cannot write a figure as {}: use .svg or .png", utf8_from_path(path));
}
