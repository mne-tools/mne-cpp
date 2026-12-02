//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     freesurfer_annotation_set.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July 2012
 * @brief    Bi-hemispheric pair of FreeSurfer annotations (lh + rh) for one parcellation atlas.
 *
 * Whole-brain parcellation analyses load one annotation file per
 * hemisphere — typically @c lh.aparc.annot and @c rh.aparc.annot — that
 * share an atlas-specific colortable but assign labels independently per
 * hemisphere. @ref mne::FreeSurferAnnotationSet bundles both into a single container so
 * downstream code can iterate over hemispheres uniformly and pair the
 * result with a matching @ref mne::FreeSurferSurfaceSet of the same subject.
 *
 * The class accepts the standard FreeSurfer atlas names exposed by
 * @c recon-all (@c aparc, @c aparc.a2009s, @c aparc.DKTatlas40,
 * @c BA, @c BA.thresh, custom atlases produced by
 * @c mris_ca_label…) and resolves them against
 * `$SUBJECTS_DIR/<id>/label/{lh|rh}.<atlas>.annot`, mirroring the path
 * convention used by @c mne.read_labels_from_annot in MNE-Python.
 */

#ifndef FS_FREESURFER_ANNOTATION_SET_H
#define FS_FREESURFER_ANNOTATION_SET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fs_global.h"
#include "freesurfer_annotation.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <map>
#include <vector>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class FreeSurferSurfaceSet;

//=============================================================================================================
/**
 * @brief Container holding the lh and/or rh @ref FreeSurferAnnotation for one parcellation atlas.
 *
 * Keyed on hemisphere id (0 = lh, 1 = rh). When loaded from a single atlas
 * name both hemispheres share the same colortable layout, so cross-hemisphere
 * region lookup is consistent. The set is intended to be aligned
 * one-to-one with an @ref FreeSurferSurfaceSet sharing the same subject and vertex
 * count per hemisphere.
 *
 * @snippet ex_fs/main.cpp fs_annotation_set_read
 */
class FSSHARED_EXPORT FreeSurferAnnotationSet
{
public:
    //=========================================================================================================
    /**
     * Default constructor
     */
    FreeSurferAnnotationSet();

    //=========================================================================================================
    /**
     * Construts the surface set by reading it of the given files.
     *
     * @param[in] subject_id         Name of subject.
     * @param[in] hemi               Which hemisphere to load {0 -> lh, 1 -> rh, 2 -> both}.
     * @param[in] atlas              Name of the atlas to load (eg. aparc.a2009s, aparc, aparc.DKTatlas40, BA, BA.thresh, ...).
     * @param[in] subjects_dir       Subjects directory.
     */
    explicit FreeSurferAnnotationSet(const std::string& subject_id, std::int32_t hemi, const std::string& atlas, const std::filesystem::path& subjects_dir);

    //=========================================================================================================
    /**
     * Construts the surface set by reading it of the given files.
     *
     * @param[in] path               path to surface directory.
     * @param[in] hemi               Which hemisphere to load {0 -> lh, 1 -> rh, 2 -> both}.
     * @param[in] atlas              Name of the atlas to load (eg. aparc.a2009s, aparc, aparc.DKTatlas40, BA, BA.thresh, ...).
     */
    explicit FreeSurferAnnotationSet(const std::filesystem::path& path, std::int32_t hemi, const std::string& atlas);

    //=========================================================================================================
    /**
     * Constructs an annotation set by assembling given annotations
     *
     * @param[in] p_LHAnnotation    Left hemisphere annotation.
     * @param[in] p_RHAnnotation    Right hemisphere annotation.
     */
    explicit FreeSurferAnnotationSet(const FreeSurferAnnotation& p_LHAnnotation, const FreeSurferAnnotation& p_RHAnnotation);

    //=========================================================================================================
    /**
     * Constructs an annotation set by reading from annotation files
     *
     * @param[in] p_sLHFileName  Left hemisphere annotation file.
     * @param[in] p_sRHFileName  Right hemisphere annotation file.
     */
    explicit FreeSurferAnnotationSet(const std::filesystem::path& p_sLHFileName, const std::filesystem::path& p_sRHFileName);

    //=========================================================================================================
    /**
     * Destroys the annotation set.
     */
    ~FreeSurferAnnotationSet()
    {
    }

    //=========================================================================================================
    /**
     * Initializes the FreeSurferAnnotationSet.
     */
    void clear();

    //=========================================================================================================
    /**
     * Returns The FreeSurferAnnotation set map
     *
     * @return the annotation set map.
     */
    inline std::map<int, FreeSurferAnnotation>& data();

    //=========================================================================================================
    /**
     * True if FreeSurferAnnotationSet is empty.
     *
     * @return true if FreeSurferAnnotationSet is empty.
     */
    inline bool empty() const;

    //=========================================================================================================
    /**
     * Insert an annotation
     *
     * @param[in] p_Annotation  FreeSurferAnnotation to insert.
     */
    void insert(const FreeSurferAnnotation& p_Annotation);

    //=========================================================================================================
    /**
     * Reads different annotation files and assembles them to a FreeSurferAnnotationSet
     *
     * @param[in] p_sLHFileName  Left hemisphere annotation file.
     * @param[in] p_sRHFileName  Right hemisphere annotation file.
     * @param[out] p_AnnotationSet   The read annotation set.
     *
     * @return true if succesfull, false otherwise.
     */
    static bool read(const std::filesystem::path& p_sLHFileName, const std::filesystem::path& p_sRHFileName, FreeSurferAnnotationSet& p_AnnotationSet);

    //=========================================================================================================
    /**
     * python labels_from_parc
     *
     * Converts annotation to a label list and colortable
     *
     * @param[in] p_surfSet              the FreeSurferSurfaceSet to read the vertex positions from.
     * @param[out] p_qListLabels         the converted labels are appended to a given list. Stored data are not affected.
     * @param[out] p_qListLabelRGBAs     the converted label RGBAs are appended to a given list. Stored data are not affected.
     * @param[out] lLabelPicks           the label names which should be picked.
     *
     * @return true if successful, false otherwise.
     */
    bool toLabels(const FreeSurferSurfaceSet& p_surfSet,
                  std::vector<Label>& p_qListLabels,
                  std::vector<Eigen::RowVector4i>& p_qListLabelRGBAs,
                  const mne::StringList& lLabelPicks = {}) const;

    //=========================================================================================================
    /**
     * Subscript operator [] to access annotation by index
     *
     * @param[in] idx    the hemisphere index (0 or 1).
     *
     * @return FreeSurferAnnotation related to the parameter index.
     */
    FreeSurferAnnotation& operator[](std::int32_t idx);

    //=========================================================================================================
    /**
     * Subscript operator [] to access annotation by index
     *
     * @param[in] idx    the hemisphere index (0 or 1).
     *
     * @return FreeSurferAnnotation related to the parameter index.
     */
    const FreeSurferAnnotation& operator[](std::int32_t idx) const;

    //=========================================================================================================
    /**
     * Subscript operator [] to access annotation by identifier
     *
     * @param[in] idt    the hemisphere identifier ("lh" or "rh").
     *
     * @return FreeSurferAnnotation related to the parameter identifier.
     */
    FreeSurferAnnotation& operator[](std::string_view idt);

    //=========================================================================================================
    /**
     * Subscript operator [] to access annotation by identifier
     *
     * @param[in] idt    the hemisphere identifier ("lh" or "rh").
     *
     * @return FreeSurferAnnotation related to the parameter identifier.
     */
    const FreeSurferAnnotation& operator[](std::string_view idt) const;

    //=========================================================================================================
    /**
     * Returns number of loaded hemispheres
     *
     * @return number of loaded hemispheres.
     */
    inline std::int32_t size() const;

private:
    std::map<int, FreeSurferAnnotation> m_annots; /**< Hemisphere annotations (lh = 0; rh = 1). */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline std::map<int, FreeSurferAnnotation>& FreeSurferAnnotationSet::data()
{
    return m_annots;
}

//=============================================================================================================

inline bool FreeSurferAnnotationSet::empty() const
{
    return m_annots.empty();
}

//=============================================================================================================

inline std::int32_t FreeSurferAnnotationSet::size() const
{
    return static_cast<std::int32_t>(m_annots.size());
}
} // NAMESPACE

#endif // FS_FREESURFER_ANNOTATION_SET_H
