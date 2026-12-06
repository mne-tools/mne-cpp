//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     dicom_file.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    DICOMImage and a minimal reader and writer of uncompressed DICOM MR images (read_dicom(), write_dicom()).
 *
 * Enough of DICOM (PS3.5, PS3.10) for the images a scanner exports for real-time fMRI: Part 10 files with or without
 * the preamble, the transfer syntaxes implicit VR little endian and explicit VR little endian, monochrome pixels of
 * 8, 16 or 32 bits (signed or unsigned, one or more frames), the tags of the image plane (rows, columns, pixel
 * spacing, slice thickness and spacing, image position and orientation, slice location), the rescale, the counters
 * and times of the acquisition, and Siemens mosaics (several slices tiled into one image, CSA tag (0019,100A)).
 * Sequences, private tags and everything else are skipped. Compressed and big-endian transfer syntaxes are
 * refused. MNE-Python reads no DICOM; nibabel and dcm2niix are the references for the geometry.
 */

#ifndef IO_DICOM_FILE_H
#define IO_DICOM_FILE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/io/io_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * One DICOM image: its plane in the patient coordinate system (LPS, millimetres), the acquisition it belongs to and
 * its pixels as rescaled numbers. A Siemens mosaic holds mosaic_images slices of slice_rows() x slice_columns() pixels
 * tiled row by row into one image; voxels() and affine() unpack it into a volume.
 *
 * @brief A DICOM MR image: plane geometry, acquisition counters and times, rescaled pixels.
 *
 * @snippet ex_acq_mri/main.cpp io_dicom_write
 *
 * @since 3.0.0
 */
struct IOSHARED_EXPORT DICOMImage
{
    std::uint16_t rows = 0;                                 /**< (0028,0010) Rows: pixels per column. */
    std::uint16_t columns = 0;                              /**< (0028,0011) Columns: pixels per row. */
    std::uint32_t frames = 1;                               /**< (0028,0008) Number of Frames. */
    std::array<double, 2> pixel_spacing{1.0, 1.0};          /**< (0028,0030) mm between rows, then between columns. */
    double slice_thickness = 0.0;                           /**< (0018,0050) mm. */
    double spacing_between_slices = 0.0;                    /**< (0018,0088) mm; 0 if absent. */
    std::optional<std::array<double, 3>> image_position;    /**< (0020,0032) Image Position (Patient): the first pixel, mm. */
    std::optional<std::array<double, 6>> image_orientation; /**< (0020,0037) Image Orientation (Patient): row and column direction cosines. */
    std::optional<double> slice_location;                   /**< (0020,1041) Slice Location, mm. */
    double rescale_slope = 1.0;                             /**< (0028,1053) Rescale Slope. */
    double rescale_intercept = 0.0;                         /**< (0028,1052) Rescale Intercept. */
    std::int32_t series_number = 0;                         /**< (0020,0011) Series Number. */
    std::int32_t acquisition_number = 0;                    /**< (0020,0012) Acquisition Number: the volume of an fMRI run. */
    std::int32_t instance_number = 0;                       /**< (0020,0013) Instance Number. */
    std::uint32_t images_in_acquisition = 0;                /**< (0020,1002) Images in Acquisition: slices per volume; 0 if absent. */
    std::optional<double> acquisition_time;                 /**< (0008,0032) Acquisition Time in seconds since midnight. */
    double repetition_time = 0.0;                           /**< (0018,0080) Repetition Time, ms. */
    double echo_time = 0.0;                                 /**< (0018,0081) Echo Time, ms. */
    std::string modality;                                   /**< (0008,0060) Modality, e.g. "MR". */
    std::string image_type;                                 /**< (0008,0008) Image Type, values separated by '\\'. */
    std::string series_instance_uid;                        /**< (0020,000E) Series Instance UID. */
    std::string sop_instance_uid;                           /**< (0008,0018) SOP Instance UID. */
    std::uint32_t mosaic_images = 0;                        /**< Siemens (0019,100A) Number of Images in Mosaic; 0 if not a mosaic. */
    std::vector<float> pixels;                              /**< rows x columns x frames, value = raw * slope + intercept, along a row first. */

    /** @return Whether the image is a Siemens mosaic. */
    [[nodiscard]] bool is_mosaic() const noexcept;

    /** @return The tiles per side of a mosaic (ceil(sqrt(mosaic_images))); 1 otherwise. */
    [[nodiscard]] std::uint32_t mosaic_tiles() const noexcept;

    /** @return Slices of the volume: mosaic_images of a mosaic, the frames otherwise. */
    [[nodiscard]] std::uint32_t slice_count() const noexcept;

    /** @return Rows of one slice. */
    [[nodiscard]] std::uint32_t slice_rows() const noexcept;

    /** @return Columns of one slice. */
    [[nodiscard]] std::uint32_t slice_columns() const noexcept;

    //=========================================================================================================
    /**
     * @return The voxels of the slices, x (along a row) fastest, then y (down the columns), then the slice: a
     *         mosaic unpacked, the frames of a multi-frame image as they are.
     */
    [[nodiscard]] std::vector<float> voxels() const;

    //=========================================================================================================
    /**
     * The affine from voxel indices (x, y, slice, 1) of voxels() to millimetres of the scanner in RAS (the DICOM LPS
     * with x and y negated, as NIfTI), row major: x along the row direction by the column spacing, y along the column
     * direction by the row spacing, slices along their normal by the spacing between slices (else the thickness),
     * from the first voxel; for a mosaic from the first slice, not from the corner of the mosaic.
     *
     * @return The affine; the identity scaled by the spacings without image position and orientation.
     */
    [[nodiscard]] std::array<double, 16> affine() const;
};

//=============================================================================================================
/**
 * How write_dicom() encodes an image.
 *
 * @brief Encoding options of write_dicom().
 *
 * @snippet ex_acq_mri/main.cpp io_dicom_write
 *
 * @since 3.0.0
 */
struct DICOMWriteOptions
{
    bool implicit_vr = false; /**< Implicit VR little endian instead of explicit VR little endian. */
    bool preamble = true;     /**< The 128-byte preamble, "DICM" and the file meta information (Part 10). */
};

//=============================================================================================================
/**
 * Reads a DICOM image with uncompressed little-endian pixels.
 *
 * @param[in] path   A DICOM file (Part 10, or a bare data set in implicit VR little endian).
 *
 * @return The image, or why it cannot be read: Io if the file cannot be read, Format if it is damaged or truncated,
 *         Unsupported for compressed or big-endian transfer syntaxes and colour images.
 *
 * @snippet ex_acq_mri/main.cpp io_dicom_write
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT Expected<DICOMImage> read_dicom(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Writes an MR image as a DICOM file with 16-bit signed pixels, raw = round((value - intercept) / slope) clamped
 * to the 16-bit range, with the tags DICOMImage holds (a mosaic with Siemens' private tag), e.g. for tests and for
 * exports of simulated scans.
 *
 * @param[in] path      The file to write.
 * @param[in] image     The image; pixels has rows x columns x frames values.
 * @param[in] options   Transfer syntax and Part 10 framing.
 *
 * @return Nothing, or Io if the file cannot be written, Format if the pixels do not match rows, columns and frames.
 *
 * @snippet ex_acq_mri/main.cpp io_dicom_write
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT Expected<void> write_dicom(const std::filesystem::path& path, const DICOMImage& image, const DICOMWriteOptions& options = {});

} // namespace mne

#endif // IO_DICOM_FILE_H
