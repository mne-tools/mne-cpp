//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mgh_reader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February 2026
 * @brief    FreeSurfer MGH / MGZ volume reader: byte-level decoder for the 284-byte fixed header, voxel buffer, and optional tag footer.
 *
 * MGH is FreeSurfer's native volume container --- a fixed 284-byte
 * big-endian header followed by a column-major voxel buffer and an
 * optional tag footer carrying scan parameters and the path to
 * @c talairach.xfm. MGZ is the same layout wrapped in a single
 * gzip stream; this reader handles both transparently by detecting
 * the @c .mgz suffix and routing the file through zlib's
 * @c MAX_WBITS+16 inflate mode before parsing.
 *
 * Output is materialised into an @ref mne::MRIVolume (slice-of-slices
 * representation) using the same per-slice pixel formats the
 * COR.fif writer expects, so the volume can be re-serialised
 * round-trip without a second conversion pass.
 *
 * File format reference:
 * https://surfer.nmr.mgh.harvard.edu/fswiki/FsTutorial/MghFormat
 *
 * MGH Header Layout (all big-endian, total 284 bytes):
 *
 * Offset  Size  Field
 * ------  ----  -----
 * 0      4   version (int32) — must be 1
 * 4      4   width (int32) — first image dimension
 * 8      4   height (int32) — second image dimension
 * 12      4   depth (int32) — third image dimension
 * 16      4   nframes (int32) — number of frames
 * 20      4   type (int32) — voxel data type (0=uchar, 1=int, 3=float, 4=short)
 * 24      4   dof (int32) — degrees of freedom
 * 28      2   goodRASflag (int16) — if > 0 the following fields are valid
 * 30     12   spacingX, spacingY, spacingZ (3×float32) — voxel sizes in mm
 * 42     36   direction cosines: xr,xa,xs, yr,ya,ys, zr,za,zs (9×float32)
 * 78     12   c_ras: cr, ca, cs (3×float32) — center RAS coordinates
 * 90    194   unused (padding to byte 284)
 *
 * Image Data (starting at byte 284):
 * width × height × depth × nframes × sizeof(type) bytes
 * Stored in column-major (Fortran) order: x varies fastest.
 *
 * Footer (after image data, optional):
 * Scan parameters: TR (float32), flipAngle (float32), TE (float32),
 * TI (float32), FoV (float32)
 * Tags: type(int32) + length(int32/int64) + data
 * TAG_OLD_SURF_GEOM (20): old surface geometry, length is int32
 * TAG_OLD_MGH_XFORM (30): old transform, length is int32
 * TAG_MGH_XFORM (31): path to talairach.xfm file, length is int64
 *
 * Ported from make_mgh_cor_set() in MNE C mne_make_cor_set by Matti Hamalainen.
 */

#ifndef MRI_MGH_READER_H
#define MRI_MGH_READER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mri_global.h"
#include "mri_volume.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Stateless decoder for FreeSurfer MGH and MGZ volume containers.
 *
 * Parses the 284-byte big-endian header, decodes the column-major voxel
 * buffer for every supported MRI type (uchar, int, float, short) and reads
 * the optional tag footer (scan parameters, @c talairach.xfm path) into an
 * @ref MRIVolume. @c .mgz inputs are inflated in-memory through zlib's
 * @c MAX_WBITS+16 gunzip mode before parsing, so callers never need to know
 * whether they are looking at the compressed or uncompressed variant.
 *
 * Format reference:
 * https://surfer.nmr.mgh.harvard.edu/fswiki/FsTutorial/MghFormat
 *
 * Ported from @c make_mgh_cor_set() in MNE C @c mne_make_cor_set by Matti
 * Hamalainen.
 *
 * @snippet ex_mri/main.cpp mgh_reader_read
 */
class MRISHARED_EXPORT MGHReader
{
public:
    //=========================================================================================================
    /**
     * @brief One tag of the footer of a FreeSurfer file.
     *
     * MGH volumes and FreeSurfer triangle surfaces end with the same kind of optional typed tags: an integer
     * identifier, a byte length and a raw payload.
     *
     * @since 3.0.0
     */
    struct Tag
    {
        int tag = 0;                 /**< Tag identifier code. */
        long long len = 0;           /**< Byte length of the tag data payload. */
        std::vector<std::byte> data; /**< Raw tag data payload. */
    };

    //=========================================================================================================
    /**
     * Reads a FreeSurfer MGH or MGZ file.
     *
     * Parses the header geometry (dimensions, voxel sizes, direction cosines,
     * center RAS), reads voxel data into per-slice MRISlice structures, and
     * extracts footer tags including the Talairach .xfm path.
     *
     * For .mgz files, automatic gzip decompression is performed via zlib.
     *
     * @param[in]  mgzFile         Path to the .mgz or .mgh file.
     * @param[out] volData          MRIVolume structure to populate.
     * @param[out] additionalTrans  Surface RAS -> RAS and, if the footer names a talairach.xfm, the Talairach chain of @ref mne::TransformSet.
     * @param[in]  subjectMriDir   Path to subject's mri/ directory (for resolving relative .xfm paths).
     * @param[in]  verbose         If true, print progress information.
     *
     * @return True on success, false on error.
     */
    static bool read(const std::string& mgzFile,
                     MRIVolume& volData,
                     std::vector<mne::Transform>& additionalTrans,
                     const std::string& subjectMriDir = {},
                     bool verbose = false);

private:
    //=========================================================================================================
    /**
     * Parses the MGH header from raw bytes.
     *
     * @param[in]  data     Raw MGH file data.
     * @param[out] volData  MRIVolume to populate with header fields.
     * @param[in]  verbose  Print header info.
     *
     * @return True on success.
     */
    static bool parseHeader(const std::vector<std::byte>& data, MRIVolume& volData, bool verbose);

    //=========================================================================================================
    /**
     * Reads voxel data and builds per-slice MRISlice structures.
     *
     * @param[in]  data     Raw MGH file data.
     * @param[out] volData  MRIVolume to populate with slice data.
     *
     * @return True on success.
     */
    static bool readVoxelData(const std::vector<std::byte>& data, MRIVolume& volData);

    //=========================================================================================================
    /**
     * Parses the MGH footer for scan parameters and tags (Talairach .xfm path).
     *
     * @param[in]  data             Raw MGH file data.
     * @param[out] volData          MRIVolume to populate with footer data.
     * @param[out] additionalTrans  Coordinate transforms found in tags.
     * @param[in]  subjectMriDir   Path to subject's mri/ directory.
     * @param[in]  verbose          Print info.
     *
     * @return True on success (footer is optional, so missing footer is not an error).
     */
    static bool parseFooter(const std::vector<std::byte>& data,
                            MRIVolume& volData,
                            std::vector<mne::Transform>& additionalTrans,
                            const std::string& subjectMriDir,
                            bool verbose);

    //=========================================================================================================
    /**
     * Returns the number of bytes per voxel for the given MGH data type.
     *
     * @param[in] type  MGH voxel data type (MRI_UCHAR, MRI_SHORT, MRI_INT, MRI_FLOAT).
     *
     * @return Bytes per voxel, or 0 if the type is unsupported.
     */
    static int bytesPerVoxel(int type);
};

} // namespace mne

#endif // MRI_MGH_READER_H
