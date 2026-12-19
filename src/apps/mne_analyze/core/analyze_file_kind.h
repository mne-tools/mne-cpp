//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_file_kind.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The kinds of files MNE Analyze opens and how a file's kind is found: by its name as MNE names its
 *           files (-ave.fif, -inv.fif, lh.pial, ...) and, for other FIFF files, by the blocks it holds.
 */

#ifndef MNE_ANALYZE_FILE_KIND_H
#define MNE_ANALYZE_FILE_KIND_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief What a file holds, as MNE Analyze opens it.
 *
 * @since 3.0.0
 */
enum class AnalyzeFileKind
{
    Unknown,              /**< Nothing MNE Analyze reads; its FIFF structure is still shown if it is a FIFF file. */
    Project,              /**< An MNA project (.mna JSON, .mnx CBOR) with its subjects, sessions and files. */
    Raw,                  /**< Raw measurement data (FIFF, EDF, BDF, BrainVision, EEGLAB, SNIRF). */
    Evoked,               /**< Evoked responses (-ave.fif). */
    Covariance,           /**< A noise covariance (-cov.fif). */
    Forward,              /**< A forward solution (-fwd.fif). */
    Inverse,              /**< An inverse operator (-inv.fif). */
    SourceSpace,          /**< Source spaces (-src.fif). */
    SourceEstimate,       /**< A source estimate (.stc, one hemisphere per file; MNE-Python's -stc.h5, every source space in one). */
    Surface,              /**< A FreeSurfer surface (lh.pial, rh.white, *.surf, ...). */
    Annotation,           /**< A FreeSurfer parcellation (.annot). */
    Label,                /**< A FreeSurfer label (.label). */
    Bem,                  /**< BEM surfaces (-bem.fif, -head.fif). */
    BemSolution,          /**< A BEM solution (-bem-sol.fif). */
    Transform,            /**< A coordinate transform (-trans.fif). */
    Digitizer,            /**< Digitizer points only (FIFF with an Isotrak block). */
    Dipoles,              /**< Fitted dipoles (.dip text, .bdip binary of xfit). */
    MriVolume,            /**< An MRI volume (.mgz, .mgh, .nii, .nii.gz). */
    Electrodes,           /**< Intracranial electrode contacts (BIDS _electrodes.tsv, a CSV of name, x, y, z). */
    ContactValues,        /**< One value per electrode contact (a CSV or TSV of name, value). */
    Image,                /**< A camera frame (PNG) shown as the video overlay of the multimodal scene. */
    TimeFrequency,        /**< Time-frequency power of MNE-Python (-tfr.h5): averaged, of continuous data or per epoch. @since 3.0.0 */
    Spectrum,             /**< A power spectrum of MNE-Python (-spectrum.h5): of continuous or averaged data or per epoch. @since 3.0.0 */
    CrossSpectralDensity, /**< Cross-spectral densities of MNE-Python (-csd.h5). @since 3.0.0 */
    SourceMorph,          /**< A source morph of MNE-Python (-morph.h5) between the source spaces of two subjects. @since 3.0.0 */
    Beamformer,           /**< An LCMV or DICS beamformer of MNE-Python (-lcmv.h5, -dics.h5). @since 3.0.0 */
    Epochs,               /**< Epochs of MNE-Python (-epo.fif). @since 3.0.0 */
    Events,               /**< Events (-eve.fif, MNE's text event files .eve, -eve.txt). @since 3.0.0 */
    Projectors            /**< SSP projectors only (-proj.fif). @since 3.0.0 */
};

//=============================================================================================================
/**
 * @param[in] kind  A kind.
 *
 * @return Its name in commands and sessions, e.g. "evoked", "source_estimate".
 *
 * @since 3.0.0
 */
std::string_view analyze_file_kind_name(AnalyzeFileKind kind) noexcept;

//=============================================================================================================
/**
 * @param[in] kind  A kind.
 *
 * @return Its name for people, e.g. "Evoked responses".
 *
 * @since 3.0.0
 */
std::string_view analyze_file_kind_label(AnalyzeFileKind kind) noexcept;

//=============================================================================================================
/**
 * The tile that shows a file of a kind best, focused when the file is opened or selected; the File contents tile shows
 * every file's structure besides.
 *
 * @param[in] kind  A kind.
 *
 * @return "raw" (the raw data browser) for raw data, "evoked" (the butterfly plot) for evoked responses, "mri"
 *         (the slices) for MRI volumes, "inspect" (the multimodal scene) for electrodes, contact values and camera
 *         frames, "brain" (the 3-D scene) for estimates, surfaces, parcellations, labels, source spaces, BEM surfaces
 *         and solutions, dipoles, transforms (the head on the MRI), forward solutions and inverse operators (their
 *         source spaces), and "files" (the File contents tile) for the rest: covariances, digitizer points, projects,
 *         time-frequency power, spectra, cross-spectral densities, source morphs, beamformers, epochs, events,
 *         projectors and files of no known kind.
 *
 * @since 3.0.0
 */
std::string_view analyze_view_of(AnalyzeFileKind kind) noexcept;

//=============================================================================================================
/**
 * @param[in] name  A name of analyze_file_kind_name().
 *
 * @return The kind, or nothing for another name.
 *
 * @since 3.0.0
 */
std::optional<AnalyzeFileKind> analyze_file_kind_from_name(std::string_view name) noexcept;

//=============================================================================================================
/**
 * @return Every kind but Unknown, in the order of the enumeration.
 *
 * @since 3.0.0
 */
std::vector<AnalyzeFileKind> analyze_file_kinds();

//=============================================================================================================
/**
 * Finds the kind of a file: by its name as MNE and FreeSurfer name their files, else, for a FIFF file, by the
 * blocks it holds (an inverse before a forward solution before epochs before evoked or raw data, events, digitizer
 * points, projectors), for an HDF5 file (.h5, .hdf5) by the keys MNE-Python saved in it, else by the rows of a CSV,
 * TSV or text table of contacts (a text file only with a header naming its columns).
 *
 * @param[in] path  The file.
 *
 * @return The kind; Unknown if it is none MNE Analyze reads.
 *
 * @since 3.0.0
 */
AnalyzeFileKind detect_analyze_file_kind(const std::filesystem::path& path);

//=============================================================================================================
/**
 * @param[in] path  A source estimate of one hemisphere, "<stem>-lh.stc" or "<stem>-rh.stc".
 *
 * @return The file of the other hemisphere; empty if the name has no hemisphere.
 *
 * @since 3.0.0
 */
std::filesystem::path analyze_stc_partner(const std::filesystem::path& path);

//=============================================================================================================
/**
 * @param[in] path  A FreeSurfer file of one hemisphere, e.g. "lh.pial", "rh.aparc.annot", "lh.V1.label".
 *
 * @return 0 for the left, 1 for the right hemisphere, -1 if the name says neither.
 *
 * @since 3.0.0
 */
int analyze_hemisphere_of(const std::filesystem::path& path);

} // namespace mne

#endif // MNE_ANALYZE_FILE_KIND_H
