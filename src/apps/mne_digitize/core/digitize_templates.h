//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_templates.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    What MNE Digitize digitizes against: montages of EEG electrodes (the standard ones of MNE-Python or the
 *           electrodes of a FIFF digitization), the head a simulated stylus touches, and the head surface the view
 *           shows (the scalp of fsaverage scaled to the fiducials, or the subject's scalp).
 */

#ifndef MNE_DIGITIZE_TEMPLATES_H
#define MNE_DIGITIZE_TEMPLATES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/fiff/acq_fiff.h>
#include <mne/base/base.h>
#include <mne/core/core.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * A standard montage of MNE-Python in its head frame, as mne.channels.make_standard_montage followed by
 * mne.channels.montage.transform_to_head: the electrodes with the idents of mne.channels.make_dig_montage and the
 * fiducials LPA, Nz and RPA of the template.
 *
 * @param[in] kind   "colin27_1020", "colin27_1010" or "colin27_1005".
 *
 * @return The montage, or NotFound for another kind.
 *
 * @since 3.0.0
 */
[[nodiscard]] Expected<DigitizationMontage> standard_digitization_montage(std::string_view kind);

//=============================================================================================================
/**
 * Whether a montage name is one of the standard montages of standard_digitization_montage (or "none"), not the name
 * of a montage read from a file.
 *
 * @param[in] name   The name, e.g. "colin27_1020".
 *
 * @return Whether it is "colin27_1020", "colin27_1010", "colin27_1005" or "none".
 *
 * @since 3.0.0
 */
[[nodiscard]] bool is_standard_digitization_montage(std::string_view name);

//=============================================================================================================
/**
 * The EEG electrodes of a FIFF file's digitization as a montage, named as mne.channels.read_dig_fif names them
 * ("EEG000" for ident 0), with their head positions and the file's fiducials.
 *
 * @param[in] path   A FIFF file with a digitization in head coordinates, e.g. a raw file or a -dig.fif.
 *
 * @return The montage, or why not: Io, NotFound (no EEG electrode or fiducials), InvalidArgument (not in head
 *         coordinates).
 *
 * @since 3.0.0
 */
[[nodiscard]] Expected<DigitizationMontage> digitization_montage_from_fif(const std::filesystem::path& path);

//=============================================================================================================
/**
 * A head for the simulated stylus when no digitization is given: the fiducials and electrodes of a montage with
 * positions, HPI coils on the places of AF7, AF8, CP5 and CP6 of colin27_1005 and head shape points on every eighth
 * other electrode of colin27_1005 above the preauricular points, all in the montage's head frame.
 *
 * @param[in] montage   A montage with positions and fiducials, e.g. colin27_1020.
 *
 * @return The points in head coordinates, or InvalidArgument (the montage has no positions).
 *
 * @since 3.0.0
 */
[[nodiscard]] Expected<DigPointSet> template_head_points(const DigitizationMontage& montage);

//=============================================================================================================
/**
 * @brief The head surface the view shows the digitization on: a scalp with the transform from its MRI frame into a
 * head frame, either fsaverage's, which is scaled to the fiducials taken, or the subject's.
 *
 * @since 3.0.0
 */
struct DigitizeHeadSurface
{
    std::string source;                                        /**< "fsaverage" or the subject's scalp file. */
    bool is_template = true;                                   /**< Whether it is scaled to the fiducials taken. */
    Eigen::MatrixX3f vertices;                                 /**< Vertices, MRI frame of the surface, m. */
    Eigen::MatrixX3i triangles;                                /**< Triangles. */
    Eigen::Matrix4d mri_to_head = Eigen::Matrix4d::Identity(); /**< Into its head frame. */
    std::array<Eigen::Vector3d, 3> fiducials;                  /**< A template's LPA, nasion and RPA in its head frame, m. */

    //=========================================================================================================
    /**
     * The scale of a template's axes that fits it to a digitization: first the distances of the fiducials taken against
     * the template's (x from LPA to RPA, y to the nasion, z their mean), then, with at least eight other points, the
     * scale of each axis that brings the template closest to the points (iterative closest points, the head frame
     * kept, the fiducials paired with the template's and weighing half as much as the other points), within 0.7 to
     * 1.4. A subject's scalp is not scaled.
     *
     * @param[in] digitization   The digitization shown on it.
     *
     * @return The scale of x, y and z; ones without fiducials or for a subject's scalp.
     */
    [[nodiscard]] Eigen::Vector3d scale_to(const HeadDigitization& digitization) const;

    //=========================================================================================================
    /**
     * @param[in] digitization   The digitization shown on it.
     *
     * @return The vertices in the head frame of the digitization, scaled by scale_to().
     */
    [[nodiscard]] Eigen::MatrixX3f head_vertices(const HeadDigitization& digitization) const;
};

//=============================================================================================================
/**
 * The scalp of fsaverage (resources general/hpiAlignment/fsaverage-head.fif) in the head frame of its fiducials
 * (fsaverage-fiducials.fif).
 *
 * @return The surface, or why it cannot be read.
 *
 * @since 3.0.0
 */
[[nodiscard]] Expected<DigitizeHeadSurface> fsaverage_head_surface();

//=============================================================================================================
/**
 * The scalp of a subject in the head frame of a recording.
 *
 * @param[in] surface   A BEM file with the head surface (e.g. bem/sample-head.fif), in MRI coordinates.
 * @param[in] trans     The head to MRI transform of the recording (-trans.fif).
 *
 * @return The surface, or why not: Io, NotFound (no head surface or transform), InvalidArgument (another frame).
 *
 * @since 3.0.0
 */
[[nodiscard]] Expected<DigitizeHeadSurface> subject_head_surface(const std::filesystem::path& surface, const std::filesystem::path& trans);

//=============================================================================================================
/**
 * @brief The MEG helmet of a system in the head frame of a recording, which MNE Scan's Digitize step shows around the
 * head once the head position is fitted.
 *
 * @since 3.0.0
 */
struct DigitizeHelmet
{
    std::string system;         /**< The helmet, e.g. "306m" (resources general/sensorSurfaces/306m.fif). */
    Eigen::MatrixX3f vertices;  /**< Vertices in head coordinates, m. */
    Eigen::MatrixX3i triangles; /**< Triangles. */
};

//=============================================================================================================
/**
 * The helmet of a MEG system in head coordinates, as mne.surface.get_meg_helmet_surf places it: its surface in device
 * coordinates moved by the device to head transform.
 *
 * @param[in] system       The helmet, "306m", "122m", "BabyMEG", "CTF_275", "KIT", "Magnes_2500wh" or "Magnes_3600wh".
 * @param[in] dev_head_t   The device to head transform, e.g. of an HPI fit.
 *
 * @return The helmet, or why it cannot be read (NotFound, InvalidArgument for another frame than the device's).
 *
 * @since 3.0.0
 */
[[nodiscard]] Expected<DigitizeHelmet> meg_helmet_surface(std::string_view system, const Eigen::Matrix4d& dev_head_t);

//=============================================================================================================
/**
 * The helmet of a MEG system, guessed from the coil types of its MEG channels as mne.channels.channels._get_meg_system
 * does: "122m", "306m", "Magnes_3600wh" or "Magnes_2500wh" (more or fewer than 150 channels), "CTF_275" or
 * "BabySQUID".
 *
 * @param[in] coil_types   The coil types of the MEG channels (ChannelInfo::chpos.coil_type), in channel order.
 *
 * @return The helmet; empty for a system without a helmet surface here (KIT and ARTEMIS123, for which MNE-Python makes one
 *         from the sensors) or without MEG channels.
 *
 * @since 3.0.0
 */
[[nodiscard]] std::string meg_helmet_system(const std::vector<int>& coil_types);

} // namespace mne

#endif // MNE_DIGITIZE_TEMPLATES_H
