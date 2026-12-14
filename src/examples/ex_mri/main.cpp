//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    MRI library: MGH/MGZ and NIfTI volumes, voxel/RAS transforms, slicing and COR sets.
 *
 * data/gradient.mgz and data/gradient.nii.gz hold the same 6x5x4 volume
 * (value = i + 10 j + 50 k) with a rotated, anisotropic voxel-to-RAS affine,
 * written by nibabel. The example checks dimensions, the affine and voxel
 * values against nibabel, slices the volume, and writes a COR set and COR.fif.
 * Exits non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/mri/mri.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

//=============================================================================================================
/**
 * @param[in] step   A direction in RAS.
 *
 * @return The RAS axis (0 = R, 1 = A, 2 = S) closest to @p step, negative (-1 - axis) if it points the other way.
 */
int ras_axis(const Vector3f& step)
{
    Index axis = 0;
    step.cwiseAbs().maxCoeff(&axis);
    return step(axis) >= 0.0f ? static_cast<int>(axis) : -1 - static_cast<int>(axis);
}

//=============================================================================================================
/**
 * Writes the axial, coronal and sagittal slices through @p ras, with a cursor at @p ras, as a figure. Each slice
 * is shown with the subject's right to the right (radiological sides marked), anterior to the right in the
 * sagittal slice and superior up.
 *
 * @param[in] voxels    Voxel values, x fastest.
 * @param[in] dims      Volume dimensions.
 * @param[in] vox2ras   Voxel-to-RAS transform, metres.
 * @param[in] ras       Cursor, metres.
 * @param[in] name      Name of the volume, for the caption.
 * @param[in] frame     Name of the RAS frame of @p vox2ras, for the caption.
 */
void write_slice_figure(const std::vector<float>& voxels, const std::array<int, 3>& dims, const Matrix4f& vox2ras, const Vector3f& ras, const std::string& name, const std::string& frame)
{
    const std::vector<MRISliceImage> planes = MRISlicer::extractOrthogonal(voxels, dims, vox2ras, ras);
    if (planes.size() != 3) {
        return;
    }
    const Vector3i cursorVoxel = MRISlicer::rasToVoxel(vox2ras, ras);
    // Horizontal and vertical RAS axis per plane: axial R/A, coronal R/S, sagittal A/S
    constexpr std::array<std::array<int, 2>, 3> axes{{{0, 1}, {0, 2}, {1, 2}}};
    constexpr std::array<const char*, 3> titles{"axial", "coronal", "sagittal"};
    constexpr std::array<std::array<const char*, 2>, 3> ends{{{"L", "R"}, {"P", "A"}, {"I", "S"}}};

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    viz::Font bold = font;
    bold.bold = true;
    constexpr double kPanel = 320.0;
    constexpr double kTitle = 30.0;
    constexpr double kMargin = 10.0;
    viz::Canvas canvas(3.0 * kPanel, kTitle + kPanel + kMargin, viz::Color::black());
    canvas.set_antialiasing(true);
    const viz::Color text{230, 230, 230};
    const viz::Color cursor{255, 200, 0};
    for (std::size_t p = 0; p < planes.size(); ++p) {
        const MRISliceImage& plane = planes[p];
        if (plane.width < 1 || plane.height < 1) {
            continue;
        }
        // Which slice direction runs along each screen axis, and whether it is flipped
        const std::array<int, 2> sliceAxes{ras_axis(plane.sliceToRas.block<3, 1>(0, 0)), ras_axis(plane.sliceToRas.block<3, 1>(0, 1))};
        const auto along = [&](int screen) {
            const int want = axes[p][static_cast<std::size_t>(screen)];
            return sliceAxes[0] == want || sliceAxes[0] == -1 - want ? 0 : 1;
        };
        const int horizontal = along(0);
        const int vertical = along(1);
        const bool flipH = sliceAxes[static_cast<std::size_t>(horizontal)] < 0;
        const bool flipV = sliceAxes[static_cast<std::size_t>(vertical)] >= 0; // image rows grow downwards
        const std::array<int, 2> sizes{plane.width, plane.height};
        const int imageWidth = sizes[static_cast<std::size_t>(horizontal)];
        const int imageHeight = sizes[static_cast<std::size_t>(vertical)];
        const std::array<float, 2> spacing{plane.sliceToRas.block<3, 1>(0, 0).norm(), plane.sliceToRas.block<3, 1>(0, 1).norm()};
        const auto toImage = [&](int column, int row) {
            const std::array<int, 2> index{column, row};
            const int x = index[static_cast<std::size_t>(horizontal)];
            const int y = index[static_cast<std::size_t>(vertical)];
            return std::array<int, 2>{flipH ? imageWidth - 1 - x : x, flipV ? imageHeight - 1 - y : y};
        };

        auto image = std::make_shared<viz::Image>(viz::Image::transparent(imageWidth, imageHeight));
        for (int row = 0; row < plane.height; ++row) {
            for (int column = 0; column < plane.width; ++column) {
                const auto value = static_cast<std::uint8_t>(std::lround(255.0f * std::clamp(1.4f * plane.pixels(column, row), 0.0f, 1.0f)));
                const std::array<int, 2> at = toImage(column, row);
                image->set_pixel(at[0], at[1], viz::Color{value, value, value, 255});
            }
        }

        // The slice at its physical aspect ratio, as large as the panel allows
        const double physicalWidth = static_cast<double>(imageWidth) * spacing[static_cast<std::size_t>(horizontal)];
        const double physicalHeight = static_cast<double>(imageHeight) * spacing[static_cast<std::size_t>(vertical)];
        const double scale = (kPanel - 2.0 * kMargin) / std::max(physicalWidth, physicalHeight);
        const viz::Rect target{static_cast<double>(p) * kPanel + 0.5 * (kPanel - physicalWidth * scale), kTitle + 0.5 * (kPanel - physicalHeight * scale),
                               physicalWidth * scale, physicalHeight * scale};
        canvas.draw_image(target, image, true);

        // The cursor: slice column and row run along the voxel axes whose steps they take
        const auto cursorIndex = [&](Index sliceColumn) {
            Index axis = 0;
            (vox2ras.block<3, 3>(0, 0).colwise() - plane.sliceToRas.block<3, 1>(0, sliceColumn)).colwise().norm().minCoeff(&axis);
            return cursorVoxel(axis);
        };
        const std::array<int, 2> at = toImage(cursorIndex(0), cursorIndex(1));
        const double cx = target.x + (at[0] + 0.5) * target.width / imageWidth;
        const double cy = target.y + (at[1] + 0.5) * target.height / imageHeight;
        canvas.set_pen(viz::Pen{cursor, 1.0, viz::LineStyle::Dash});
        canvas.draw_line({target.left(), cy}, {target.right(), cy});
        canvas.draw_line({cx, target.top()}, {cx, target.bottom()});
        canvas.set_pen(viz::Pen{cursor, 2.0});
        canvas.set_brush(viz::Brush{});
        canvas.draw_ellipse({cx, cy}, 6.0, 6.0);

        canvas.set_pen(text);
        canvas.set_font(bold);
        canvas.draw_text(viz::Rect{static_cast<double>(p) * kPanel, 0.0, kPanel, kTitle}, viz::Align::Center, std::format("{}, slice {}", titles[p], plane.sliceIndex));
        canvas.set_font(font);
        const auto [left, right] = ends[static_cast<std::size_t>(axes[p][0])];
        const auto [bottom, top] = ends[static_cast<std::size_t>(axes[p][1])];
        canvas.draw_text(viz::Rect{target.left() + 4.0, target.center().y - 10.0, 20.0, 20.0}, viz::Align::Left | viz::Align::VCenter, left);
        canvas.draw_text(viz::Rect{target.right() - 24.0, target.center().y - 10.0, 20.0, 20.0}, viz::Align::Right | viz::Align::VCenter, right);
        canvas.draw_text(viz::Rect{target.center().x - 10.0, target.top() + 2.0, 20.0, 20.0}, viz::Align::HCenter | viz::Align::Top, top);
        canvas.draw_text(viz::Rect{target.center().x - 10.0, target.bottom() - 22.0, 20.0, 20.0}, viz::Align::HCenter | viz::Align::Bottom, bottom);
    }
    const std::filesystem::path figure = viz::FigureWriter::save(canvas.take(), "orthogonal_slices",
                                                                 std::format("Axial, coronal and sagittal slices of {} ({} x {} x {} voxels) through the cursor at {} "
                                                                             "({:.0f}, {:.0f}, {:.0f}) mm, voxel ({}, {}, {}), cut with MRISlicer::extractOrthogonal.",
                                                                             name, dims[0], dims[1], dims[2], frame, 1000.0f * ras.x(), 1000.0f * ras.y(), 1000.0f * ras.z(),
                                                                             cursorVoxel.x(), cursorVoxel.y(), cursorVoxel.z()));
    if (frame == "surface RAS") {
        // Where the figure puts the cursor: its position in surface RAS, the MRI coordinates of the subject, and its voxel
        viz::FigurePlacement placement;
        placement.add("cursor").at(Position(ras, FIFFV_COORD_MRI)).in_voxel(cursorVoxel.x(), cursorVoxel.y(), cursorVoxel.z());
        placement.save(figure);
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves
    CommandLineParser parser;
    parser.add_option({{"dataDir"}, "Directory with gradient.mgz and gradient.nii.gz <dir>.", "dir", MNE_EX_MRI_DATA_DIR});
    parser.add_option({{"t1"}, "T1 volume <file> sliced for the figure; without it the fixture is sliced.", "file", appDir + "/../resources/data/MNE-sample-data/subjects/sample/mri/T1.mgz"});
    parser.add_option({{"cursor"}, "Surface RAS point <x,y,z> in mm the T1 slices go through.", "x,y,z", "-43,-15,35"});
    parser.process(argc, argv, "ex_mri", MNE_CPP_VERSION);
    const std::string dataDir = parser.value("dataDir");
    bool ok = true;

    // nibabel affine of the fixture, in mm
    Matrix4f nibabelAffine;
    nibabelAffine << -1.0f, 0.0f, 0.0f, 3.0f, 0.0f, 0.0f, 1.5f, -2.0f, 0.0f, -2.0f, 0.0f, 4.0f, 0.0f, 0.0f, 0.0f, 1.0f;

    //! [mgh_reader_read]
    MRIVolume mgh;
    std::vector<mne::Transform> extraTransforms; // e.g. Talairach, if the footer names one
    MGHReader::read(dataDir + "/gradient.mgz", mgh, extraTransforms);
    const Matrix4f vox2ras = mgh.computeVox2Ras();            // scanner RAS, metres
    const std::vector<float> voxels = mgh.voxelDataAsFloat(); // x fastest
    //! [mgh_reader_read]
    Matrix4f vox2rasMm = vox2ras;
    vox2rasMm.block<3, 4>(0, 0) *= 1000.0f;
    ok &= expect(mgh.dims() == std::array<int, 3>{6, 5, 4} && (vox2rasMm - nibabelAffine).cwiseAbs().maxCoeff() < 1e-4f && voxels.size() == 120 && voxels[2 + 6 * (3 + 5 * 1)] == 82.0f,
                 "MGZ: 6x5x4 voxels, vox2ras and voxel (2,3,1) = 82 match nibabel");

    //! [mri_volume_read]
    MRIVolume nifti;
    nifti.read(dataDir + "/gradient.nii.gz"); // the suffix selects the NIfTI reader
    //! [mri_volume_read]
    Matrix4f niftiMm = nifti.computeVox2Ras();
    niftiMm.block<3, 4>(0, 0) *= 1000.0f;
    ok &= expect(nifti.isValid() && nifti.dims() == mgh.dims() && nifti.voxelDataAsFloat() == voxels && (niftiMm - nibabelAffine).cwiseAbs().maxCoeff() < 1e-4f,
                 "NIfTI: same voxels and affine as the MGZ");

    //! [nifti_reader_read]
    MRIVolume direct;
    NIfTIReader::read(dataDir + "/gradient.nii.gz", direct);
    //! [nifti_reader_read]
    ok &= expect(direct.voxelDataAsFloat() == voxels, "NIfTIReader::read equals MRIVolume::read");

    //! [mri_slicer_usage]
    const Vector3f ras(0.001f, -0.0005f, -0.002f); // metres; voxel (2,3,1)
    const Vector3i voxel = MRISlicer::rasToVoxel(vox2ras, ras);
    const std::vector<MRISliceImage> planes = MRISlicer::extractOrthogonal(voxels, mgh.dims(), vox2ras, ras); // axial, coronal, sagittal
    //! [mri_slicer_usage]
    ok &= expect(voxel == Vector3i(2, 3, 1) && (MRISlicer::voxelToRas(vox2ras, voxel) - ras).norm() < 1e-7f && planes.size() == 3,
                 std::format("RAS (1, -0.5, -2) mm -> voxel ({}, {}, {}); three orthogonal planes", voxel(0), voxel(1), voxel(2)));

    // A COR set is 256 coronal 256x256 byte slices
    const TemporaryDirectory dir("ex_mri");
    const std::filesystem::path corDir = dir.file_path("T1");
    std::filesystem::create_directories(corDir);
    for (int k = 0; k < 256; ++k) {
        const std::filesystem::path slice = corDir / std::format("COR-{:03}", k + 1);
        const std::vector<std::byte> pixels(256 * 256, static_cast<std::byte>(k));
        if (!write_file_bytes(slice, pixels)) {
            std::println(stderr, "cannot write {}", utf8_from_path(slice));
            return EXIT_FAILURE;
        }
    }

    //! [freesurfer_cor_reader_read]
    std::vector<MRISlice> corSlices;
    FreeSurferCORReader::read(utf8_from_path(corDir), corSlices);
    //! [freesurfer_cor_reader_read]
    ok &= expect(corSlices.size() == 256 && corSlices[7].pixels.size() == 256 * 256 && corSlices[7].pixels[0] == 7,
                 std::format("COR set: {} slices of 256x256, slice 7 holds 7", corSlices.size()));

    //! [cor_fiff_writer_write]
    const std::filesystem::path corFif = dir.file_path("COR.fif");
    CORFIFFWriter::write(utf8_from_path(corFif), corSlices, extraTransforms);
    //! [cor_fiff_writer_write]
    const std::uintmax_t corFifSize = std::filesystem::exists(corFif) ? std::filesystem::file_size(corFif) : 0;
    ok &= expect(corFifSize > 256 * 256 * 256, std::format("COR.fif written ({} bytes)", corFifSize));

    //! [mri_slicer_figure]
    // The orthogonal slices of a T1 volume through a cursor in surface RAS, or of the fixture without one
    if (viz::FigureWriter::enabled()) {
        const StringList cursorValues = split(parser.value("cursor"), ',');
        Vector3f cursor = Vector3f::Zero();
        for (int i = 0; i < 3 && i < std::ssize(cursorValues); ++i) {
            cursor(i) = 0.001f * static_cast<float>(to_double(cursorValues[static_cast<std::size_t>(i)]).value_or(0.0));
        }
        MRIVolume t1;
        std::vector<mne::Transform> t1Transforms;
        const std::filesystem::path t1Path = path_from_utf8(parser.value("t1"));
        if (std::filesystem::exists(t1Path) && MGHReader::read(parser.value("t1"), t1, t1Transforms) && t1.isValid()) {
            write_slice_figure(t1.voxelDataAsFloat(), t1.dims(), t1.computeVox2RasTkr(), cursor, utf8_from_path(t1Path.filename()), "surface RAS");
        } else {
            write_slice_figure(voxels, mgh.dims(), vox2ras, ras, "the gradient.mgz fixture", "scanner RAS");
        }
    }
    //! [mri_slicer_figure]

    std::println("{}", ok ? "All mri checks passed." : "mri checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
