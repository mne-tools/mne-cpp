//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_trans_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing coordinate transforms: FIFF files, MNE-C text files and MNI .xfm files.
 *
 * The functions read and write the @ref mne::Transform and @ref mne::TransformSet of mne_core, as
 * @c mne.read_trans and @c mne.write_trans do in MNE-Python. Include @c mne/core/transform.h to use the
 * labelled transforms; read_xfm() needs only this header.
 */

#ifndef IO_FIFF_TRANS_IO_H
#define IO_FIFF_TRANS_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <filesystem>
#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class FIFFDirNode;
class FIFFStream;
class Transform;
class TransformSet;

//=============================================================================================================
/**
 * Reads the first coordinate transform of a FIFF file, as mne.read_trans.
 *
 * @param[in] path   FIFF file holding the coordinate transform.
 *
 * @return The transform, or why the file holds none.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Transform> read_trans(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Reads the transform between two coordinate frames from a FIFF file; one stored the other way round is
 * returned inverted.
 *
 * @param[in] path   FIFF file holding the coordinate transform.
 * @param[in] from   Source coordinate frame.
 * @param[in] to     Destination coordinate frame.
 *
 * @return The transform, or why the file holds none between these frames.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Transform> read_trans(const std::filesystem::path& path, int from, int to);

//=============================================================================================================
/**
 * Reads the transform between two coordinate frames from a block of an open FIFF stream; one stored the other
 * way round is returned inverted.
 *
 * @param[in] stream   The FIFF stream.
 * @param[in] node     The directory node to search.
 * @param[in] from     Source coordinate frame.
 * @param[in] to       Destination coordinate frame.
 *
 * @return The transform, or NotFound.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Transform> read_trans(FIFFStream& stream,
                                                                  const std::shared_ptr<FIFFDirNode>& node,
                                                                  int from,
                                                                  int to);

//=============================================================================================================
/**
 * Reads a transform from a text file of four rows, rotation and translation in mm, as MNE-C writes it.
 *
 * @param[in] path   Text file; '#' starts a comment.
 * @param[in] from   Source coordinate frame.
 * @param[in] to     Destination coordinate frame.
 *
 * @return The transform with its translation in m, or why the file cannot be read.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Transform> read_trans_ascii(const std::filesystem::path& path, int from, int to);

//=============================================================================================================
/**
 * Writes a transform to a new FIFF file, as mne.write_trans.
 *
 * @param[in] path    FIFF file to create.
 * @param[in] trans   The transform.
 *
 * @return Nothing, or why the file cannot be written.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_trans(const std::filesystem::path& path, const Transform& trans);

//=============================================================================================================
/**
 * Reads the linear transform of a FreeSurfer/MNI @c .xfm file as it is stored, in double precision, as MNE-Python's
 * _read_fs_xfm does.
 *
 * @param[in] path   Path to the @c .xfm file, e.g. @c mri/transforms/talairach.xfm (scanner RAS -> MNI Talairach).
 *
 * @return A column-major 4 x 4 @c Transform3D<double> with translation in mm at indices 12–14, or why not:
 *         Io if the file cannot be read, Format if it holds no linear transform of 12 values.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<std::array<double, 16>> read_xfm(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Reads the scanner RAS -> MNI Talairach transform of a FreeSurfer/MNI @c .xfm file
 * (MNE-C read_mni_coord_transform_file).
 *
 * @param[in] path   Path to the @c .xfm file, usually @c mri/transforms/talairach.xfm in the subject directory.
 *
 * @return The transform in metres, or an empty transform if the file holds no linear transform.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Transform read_mni_transform(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Takes every transform of the chain stored in a FIFF file, such as a @c -trans.fif file or a @c COR.fif MRI
 * set (MNE-C mne_collect_transforms), into a transform set. Transforms already in the set are replaced, so read
 * the MRI set first and the coregistration last.
 *
 * @param[in] path         FIFF file path.
 * @param[in, out] chain   The transform set.
 *
 * @return The number of transforms taken from the file, or -1 if the file cannot be opened.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT int read_trans_chain(const std::filesystem::path& path, TransformSet& chain);

//=============================================================================================================
/**
 * Writes every non-empty transform of a transform set, head -> MRI first.
 *
 * @param[in] stream   An open FIFF stream.
 * @param[in] chain    The transform set.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT void write_trans_chain(FIFFStream& stream, const TransformSet& chain);

} // namespace mne

#endif // IO_FIFF_TRANS_IO_H
