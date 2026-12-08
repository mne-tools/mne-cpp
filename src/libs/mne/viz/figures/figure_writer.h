//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     figure_writer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    FigureWriter class declaration: writes the figures of examples as captioned PNG files, without Qt.
 */

#ifndef VIZ_FIGURE_WRITER_H
#define VIZ_FIGURE_WRITER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "display_list.h"
#include <mne/viz/viz_global.h>
#include <mne/base/error.h>
#include <mne/base/raster_image.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief Writes the figures of examples and tools as PNG files into the directory named by @c MNE_CPP_FIGURE_DIR.
 *
 * Without the environment variable nothing is written, so a program saves its figures unconditionally and stays
 * quiet in normal runs. Files are named @c NN_<name>.png with one counter per process (01, 02, ...), so the
 * figures keep the order in which they were saved; the caption is stored in the PNG @c Description text chunk,
 * where the example gallery reads it.
 *
 * @snippet ex_viz_figures/main.cpp figure_writer_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT FigureWriter
{
public:
    //=========================================================================================================
    /**
     * @return The value of @c MNE_CPP_FIGURE_DIR, or an empty path when figures are not written.
     *
     * @since 3.0.0
     */
    static std::filesystem::path directory();

    //=========================================================================================================
    /**
     * @return Whether figures are written, i.e. whether @c MNE_CPP_FIGURE_DIR is set.
     *
     * @since 3.0.0
     */
    static bool enabled();

    //=========================================================================================================
    /**
     * Takes the next figure number and returns the file of that figure; the file is not written.
     *
     * @param[in] name   File name stem; characters other than letters, digits, '-' and '_' become '_'.
     *
     * @return directory() / "NN_<name>.png", or an empty path (without taking a number) when figures are not
     *         written.
     *
     * @since 3.0.0
     */
    static std::filesystem::path next_path(const std::string& name);

    //=========================================================================================================
    /**
     * Writes @p image as the next figure.
     *
     * @param[in] image     The figure.
     * @param[in] name      File name stem, as for next_path().
     * @param[in] caption   Caption shown below the figure, stored in the PNG @c Description text chunk.
     *
     * @return The path of the written PNG, or an empty path when figures are not written, the image is empty or
     *         writing failed.
     *
     * @since 3.0.0
     */
    static std::filesystem::path save(const RasterImage& image, const std::string& name, const std::string& caption);

    //=========================================================================================================
    /**
     * Writes an RGBA image, e.g. one of SoftwareRenderer or BrainSnapshot, as the next figure, composed over
     * white.
     *
     * @param[in] image     The figure, not premultiplied.
     * @param[in] name      File name stem, as for next_path().
     * @param[in] caption   Caption shown below the figure.
     *
     * @return The path of the written PNG, or an empty path as for save(const RasterImage&, ...).
     *
     * @since 3.0.0
     */
    static std::filesystem::path save(const Image& image, const std::string& name, const std::string& caption);

    //=========================================================================================================
    /**
     * Renders a figure with to_raster() and the bundled fonts (FontLibrary::shared()), anti-aliased, and writes
     * it as the next figure. A figure without background is drawn on white.
     *
     * @param[in] figure    The figure, e.g. of a SceneFigure, LineChart or Canvas.
     * @param[in] name      File name stem, as for next_path().
     * @param[in] caption   Caption shown below the figure.
     * @param[in] scale     Image pixels per figure pixel; 2 gives sharp figures on high-resolution screens.
     *
     * @return The path of the written PNG, or an empty path as for save(const RasterImage&, ...).
     *
     * @since 3.0.0
     */
    static std::filesystem::path save(const DisplayList& figure, const std::string& name, const std::string& caption, double scale = 2.0);

    //=========================================================================================================
    /**
     * Writes a figure to a file chosen by the user, whatever @c MNE_CPP_FIGURE_DIR says, in the format of its
     * extension: @c .svg as vector graphics with write_svg(), @c .png as an image rendered with to_raster() and the
     * bundled fonts (FontLibrary::shared()). This is the export of the applications' plots.
     *
     * @param[in] figure   The figure, e.g. a picture of a SceneFigure.
     * @param[in] path     The file; its extension (case-insensitive) picks the format.
     * @param[in] scale    Image pixels per figure pixel of a PNG.
     *
     * @return Nothing, an Unsupported error for another extension, or an Io error if the file cannot be written.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<void> write(const DisplayList& figure, const std::filesystem::path& path,
                                              double scale = 1.0);
};

} // namespace mne::viz

#endif // VIZ_FIGURE_WRITER_H
