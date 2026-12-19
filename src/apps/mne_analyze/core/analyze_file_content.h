//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_file_content.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A file as MNE Analyze opens it: the data read by the library reader of its kind and its report - the
 *           file's structure (the FIFF block and tag tree, the MNA document tree, the parts of other files), its
 *           metadata, its channels and the coordinate frames its positions are in.
 */

#ifndef MNE_ANALYZE_FILE_CONTENT_H
#define MNE_ANALYZE_FILE_CONTENT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_file_kind.h"

#include <mne/base/base.h>
#include <mne/channels/channels.h>
#include <mne/core/core.h>
#include <mne/dsp/tfr/tfr_io.h>
#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/io/fiff/fiff_epochs_io.h>
#include <mne/mna/mna.h>
#include <mne/mri/mri.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <filesystem>
#include <map>
#include <memory>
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
 * @brief A node of a file's structure: a FIFF block or tag, a key of an MNA document, a part of a file.
 *
 * @since 3.0.0
 */
struct AnalyzeTreeNode
{
    std::string text;                      /**< What it is, e.g. "evoked" or "FIFF_NCHAN". */
    std::string detail;                    /**< Its value, type or size, e.g. "int32 · 4 B · 366". */
    std::vector<AnalyzeTreeNode> children; /**< Its parts. */

    /** @return The node and its children as JSON: {"text", "detail", "children"}. */
    [[nodiscard]] JSONObject to_json() const;

    /** @return The number of nodes of the tree below and including this one. */
    [[nodiscard]] std::size_t count() const;
};

//=============================================================================================================
/**
 * @brief A channel of a measurement as the File contents tile lists it.
 *
 * @since 3.0.0
 */
struct AnalyzeChannel
{
    std::string name;  /**< Its name. */
    std::string type;  /**< "grad", "mag", "eeg", "eog", "ecg", "stim", "misc", ... */
    std::string unit;  /**< Its unit, e.g. "T/m". */
    std::string frame; /**< The frame of its position: "device" for MEG, "head" for EEG; empty without one. */
    bool bad = false;  /**< Whether the file marks it bad. */
};

//=============================================================================================================
/**
 * @brief What the File contents tile shows of a file: its format, metadata, channels, coordinate frames and structure.
 *
 * @since 3.0.0
 */
struct AnalyzeFileReport
{
    AnalyzeFileKind kind = AnalyzeFileKind::Unknown;         /**< What the file holds. */
    std::string format;                                      /**< Its format, e.g. "FIFF", "MNA (JSON)", "FreeSurfer surface". */
    std::vector<std::pair<std::string, std::string>> facts;  /**< Metadata as label and value, in the order shown. */
    std::vector<AnalyzeChannel> channels;                    /**< Its channels, for measurement files. */
    std::vector<std::pair<std::string, std::string>> frames; /**< What lies in which coordinate frame, e.g. {"MEG sensors", "device"}. */
    AnalyzeTreeNode structure;                               /**< The file's structure. */

    /** @return The report as JSON: {"kind", "format", "facts", "channels", "frames", "structure"}. */
    [[nodiscard]] JSONObject to_json(bool with_structure = true) const;

    /** @return The value of a fact; empty if the report has none of that label. */
    [[nodiscard]] std::string fact(std::string_view label) const;
};

//=============================================================================================================
/**
 * @brief A file read by MNE Analyze: what it holds, read by the library reader of its kind, and its report.
 *
 * Exactly the members of the kind are set; the others stay empty.
 *
 * @since 3.0.0
 */
struct AnalyzeFileContent
{
    AnalyzeFileKind kind = AnalyzeFileKind::Unknown; /**< What the file holds. */
    std::filesystem::path path;                      /**< The file. */
    AnalyzeFileReport report;                        /**< What the File contents tile shows. */

    std::shared_ptr<const Project> project;                             /**< Project. */
    std::shared_ptr<const Info> info;                                   /**< Raw, Evoked, Digitizer: the measurement info. */
    std::optional<std::array<int, 2>> raw_samples;                      /**< Raw: first and last sample. */
    std::shared_ptr<const EvokedSet> evoked;                            /**< Evoked. */
    std::shared_ptr<const Covariance> covariance;                       /**< Covariance. */
    std::shared_ptr<const Forward> forward;                             /**< Forward. */
    std::shared_ptr<const InverseOperator> inverse;                     /**< Inverse. */
    std::shared_ptr<const SourceSpaces> source_spaces;                  /**< SourceSpace. */
    std::shared_ptr<const SourceEstimate> estimate;                     /**< SourceEstimate: this hemisphere's estimate, every source space of an -stc.h5. */
    int hemisphere = -1;                                                /**< SourceEstimate, Surface, Annotation, Label: 0 left, 1 right, -1 unknown. */
    std::shared_ptr<const FreeSurferSurface> surface;                   /**< Surface. */
    std::shared_ptr<const FreeSurferAnnotation> annotation;             /**< Annotation. */
    std::shared_ptr<const Label> label;                                 /**< Label. */
    std::shared_ptr<const BEMSurfaceSet> bem;                           /**< Bem, BemSolution. */
    std::shared_ptr<const Transform> transform;                         /**< Transform. */
    std::shared_ptr<const DigPointSet> digitizer;                       /**< Digitizer, Raw, Evoked: the digitizer points (head coordinates). */
    std::shared_ptr<const Dipole> dipoles;                              /**< Dipoles. */
    std::shared_ptr<const MRIVolume> volume;                            /**< MriVolume. */
    std::shared_ptr<const IEEGImplantation> electrodes;                 /**< Electrodes. */
    std::string electrode_frame;                                        /**< Electrodes: "mri" (surface RAS), "head" or "scanner" (scanner RAS of the T1). */
    std::shared_ptr<const std::map<std::string, float>> contact_values; /**< ContactValues. */
    std::shared_ptr<const RasterImage> image;                           /**< Image: the camera frame. */
    std::shared_ptr<const std::vector<TFR>> tfrs;                       /**< TimeFrequency: one TFR per condition. @since 3.0.0 */
    std::shared_ptr<const SpectrumOrEpochs> spectrum;                   /**< Spectrum. @since 3.0.0 */
    std::shared_ptr<const CrossSpectralDensity> csd;                    /**< CrossSpectralDensity. @since 3.0.0 */
    std::shared_ptr<const SourceMorph> morph;                           /**< SourceMorph. @since 3.0.0 */
    std::shared_ptr<const Beamformer> beamformer;                       /**< Beamformer. @since 3.0.0 */
    std::shared_ptr<const EpochsFile> epochs;                           /**< Epochs. @since 3.0.0 */
    std::shared_ptr<const Events> events;                               /**< Events. @since 3.0.0 */
    std::shared_ptr<const std::vector<Projection>> projectors;          /**< Projectors. @since 3.0.0 */
};

//=============================================================================================================
/**
 * Reads a file with the library reader of its kind and makes its report.
 *
 * @param[in] path  The file.
 * @param[in] kind  Its kind; Unknown to find it (detect_analyze_file_kind()). A FIFF file of no kind MNE Analyze
 *                  reads still opens, with its structure.
 *
 * @return The file's content, or why it does not read (NotFound, Format, IO).
 *
 * @since 3.0.0
 */
Expected<AnalyzeFileContent> read_analyze_file(const std::filesystem::path& path, AnalyzeFileKind kind = AnalyzeFileKind::Unknown);

//=============================================================================================================
/**
 * Reads a source estimate file: an .stc file of one hemisphere, or an estimate MNE-Python saved as HDF5
 * (<stem>-stc.h5, read_source_estimate_h5()) with every source space in one file.
 *
 * @param[in] path  The file.
 *
 * @return The estimate; spaceSizes holds the vertex counts of the source spaces of an -stc.h5 file.
 *
 * @since 3.0.0
 */
Expected<SourceEstimate> read_analyze_estimate(const std::filesystem::path& path);

//=============================================================================================================
/**
 * @param[in] estimate  A source estimate.
 *
 * @return Whether it is a surface estimate of both hemispheres with one row per vertex, which MNE Analyze shows on
 *         the cortex from one file (an -stc.h5 file of a SourceEstimate of MNE-Python).
 *
 * @since 3.0.0
 */
bool analyze_is_cortical_pair(const SourceEstimate& estimate);

//=============================================================================================================
/**
 * @param[in] whole  A surface estimate of both hemispheres (analyze_is_cortical_pair()).
 *
 * @return The estimates of the left and right hemisphere, as an -lh.stc and an -rh.stc file hold them.
 *
 * @since 3.0.0
 */
std::array<SourceEstimate, 2> analyze_split_hemispheres(const SourceEstimate& whole);

//=============================================================================================================
/**
 * @param[in] path      A FIFF file.
 * @param[in] values    Whether small tags show their value (numbers, strings, ids).
 *
 * @return The tree of its blocks and tags, as mne_show_fiff lists them; runs of one tag kind are one node.
 *
 * @since 3.0.0
 */
Expected<AnalyzeTreeNode> analyze_fiff_structure(const std::filesystem::path& path, bool values = true);

//=============================================================================================================
/**
 * @param[in] path  An HDF5 file: MNE-Python's -stc.h5, -tfr.h5, -spectrum.h5, ..., a SNIRF file or a MAT-file of
 *                  MATLAB v7.3 (an EEGLAB .set file).
 *
 * @return The tree of its groups and datasets, each dataset with its type and shape; Format for no HDF5 file.
 *
 * @since 3.0.0
 */
Expected<AnalyzeTreeNode> analyze_hdf5_structure(const std::filesystem::path& path);

//=============================================================================================================
/**
 * @param[in] json  A JSON document.
 * @param[in] name  Name of its root.
 *
 * @return The tree of its keys and items; embedded data is shown by its size.
 *
 * @since 3.0.0
 */
AnalyzeTreeNode analyze_json_structure(const JSONValue& json, const std::string& name);

//=============================================================================================================
/**
 * @param[in] kind  The kind of a channel (FIFFV_*_CH).
 * @param[in] unit  Its unit (FIFF_UNIT_*), which tells magnetometers from gradiometers.
 *
 * @return Its type as MNE-Python names it: "grad", "mag", "eeg", "eog", "ecg", "emg", "stim", "misc", ...
 *
 * @since 3.0.0
 */
std::string analyze_channel_type(int kind, int unit);

} // namespace mne

#endif // MNE_ANALYZE_FILE_CONTENT_H
