//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     raw.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.0
 * @date     September 2012
 * @brief    Continuous raw recording: Info plus a source that reads sample segments on demand.
 *
 * @ref mne::Raw represents a continuous ("raw") recording: a @ref mne::Info
 * describing the channels and acquisition setup, the first and last sample
 * indices, the per-channel calibration vector, the SSP operator, the
 * compensator and a @ref mne::RawSource that reads segments from the file
 * format holding the samples (for FIFF, read_raw_fif() in
 * @c fiff_raw_io.h gives a source that seeks directly to the data
 * buffers covering a requested sample range). Drop-in counterpart of
 * @c mne.io.Raw in MNE-Python.
 */

#ifndef CORE_RAW_H
#define CORE_RAW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "annotations.h"
#include "core_global.h"
#include "info.h"
#include <mne/base/string_utils.h>
#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Raw;

//=============================================================================================================
/**
 * @brief Where a @ref Raw reads its samples from: the file format that holds them.
 *
 * A reader of a file format (FIFF, ...) gives the raw data a source that knows where each sample is stored,
 * so segments are read on demand rather than loaded at once.
 *
 * @since 3.0.0
 */
class CORESHARED_EXPORT RawSource
{
public:
    virtual ~RawSource();

    //=========================================================================================================
    /**
     * Reads a segment of the recording, calibrated, compensated and projected as the raw data prescribes.
     *
     * @param[in] raw          The raw data: its measurement info, sample range, calibrations, projector and
     *                         compensator.
     * @param[out] data        The data matrix (channels x samples).
     * @param[out] times       The time values corresponding to the samples.
     * @param[out] multSegment The multiplication matrix used (compensator, projection, calibration).
     * @param[in] from         First sample to include; -1 for the first sample of the data.
     * @param[in] to           Last sample to include; -1 for the last sample of the data.
     * @param[in] sel          Channel selection; empty for all channels.
     * @param[in] do_debug     Print diagnostic output while reading.
     *
     * @return Whether the segment could be read.
     *
     * @since 3.0.0
     */
    virtual bool read_segment(const Raw& raw,
                              Eigen::MatrixXd& data,
                              Eigen::MatrixXd& times,
                              Eigen::SparseMatrix<double>& multSegment,
                              std::int32_t from,
                              std::int32_t to,
                              const Eigen::RowVectorXi& sel,
                              bool do_debug) const = 0;
};

//=============================================================================================================
/**
 * @brief Continuous raw recording: @ref Info plus a @ref RawSource that reads sample segments on demand.
 *
 * The source of the file format jumps straight to the samples covering the
 * requested window, decodes them through the channel cals, the compensator
 * and the active projectors and returns a contiguous channel × sample Eigen
 * matrix without rescanning the file.
 *
 * Open a recording and pick the MEG channels plus the trigger channel:
 *
 * @snippet ex_read_raw/main.cpp fiff_raw_data_open
 *
 * Read a window of the picked channels, in seconds or in samples:
 *
 * @snippet ex_read_raw/main.cpp fiff_raw_data_read_segment
 */
class CORESHARED_EXPORT Raw
{
public:
    /** Constructs empty raw data. */
    Raw() = default;

    // Raw data owns its source, so it moves but does not copy
    Raw(const Raw&) = delete;
    Raw& operator=(const Raw&) = delete;
    Raw(Raw&&) noexcept = default;
    Raw& operator=(Raw&&) noexcept = default;
    ~Raw();

    //=========================================================================================================
    /**
     * Resets to empty raw data.
     */
    void clear();

    /** @return Whether there is no recording. */
    bool empty() const
    {
        return first_samp == -1 && info.empty();
    }

    //=========================================================================================================
    /**
     * Read a specific raw data segment
     *
     * @param[out] data      returns the data matrix (channels x samples).
     * @param[out] times     returns the time values corresponding to the samples.
     * @param[in] from       first sample to include. If omitted, defaults to the first sample in data (optional).
     * @param[in] to         last sample to include. If omitted, defaults to the last sample in data (optional).
     * @param[in] sel        channel selection vector (optional).
     * @param[in] do_debug Print diagnostic output while reading.
     *
     * @return true if succeeded, false otherwise.
     */
    bool read_raw_segment(Eigen::MatrixXd& data,
                          Eigen::MatrixXd& times,
                          std::int32_t from = -1,
                          std::int32_t to = -1,
                          const Eigen::RowVectorXi& sel = Eigen::RowVectorXi(),
                          bool do_debug = false) const;

    //=========================================================================================================
    /**
     * Read a specific raw data segment
     *
     * @param[out] data      returns the data matrix (channels x samples).
     * @param[out] times     returns the time values corresponding to the samples.
     * @param[out] multSegment used multiplication matrix (compensator,projection,calibration).
     * @param[in] from       first sample to include. If omitted, defaults to the first sample in data (optional).
     * @param[in] to         last sample to include. If omitted, defaults to the last sample in data (optional).
     * @param[in] sel        channel selection vector (optional).
     * @param[in] do_debug Print diagnostic output while reading.
     *
     * @return true if succeeded, false otherwise.
     */
    bool read_raw_segment(Eigen::MatrixXd& data,
                          Eigen::MatrixXd& times,
                          Eigen::SparseMatrix<double>& multSegment,
                          std::int32_t from = -1,
                          std::int32_t to = -1,
                          const Eigen::RowVectorXi& sel = Eigen::RowVectorXi(),
                          bool do_debug = false) const;

    //=========================================================================================================
    /**
     * Read a specific raw data segment
     *
     * @param[out] data      returns the data matrix (channels x samples).
     * @param[out] times     returns the time values corresponding to the samples.
     * @param[in] from       starting time of the segment in seconds.
     * @param[in] to         end time of the segment in seconds.
     * @param[in] sel        optional channel selection vector.
     *
     * @return true if succeeded, false otherwise.
     */
    bool read_raw_segment_times(Eigen::MatrixXd& data,
                                Eigen::MatrixXd& times,
                                float from,
                                float to,
                                const Eigen::RowVectorXi& sel = Eigen::RowVectorXi()) const;

    //=========================================================================================================
    /**
     * Activates the SSP projectors of the measurement info and builds the operator read() applies, as
     * mne.io.Raw.apply_proj prepares it.
     *
     * @return The rank of the operator; 0 when there are no projectors or none applies to these channels.
     */
    int activate_projections();

    //=========================================================================================================
    /**
     * Sets up the CTF/4D compensator that read() applies to bring the data to another gradient compensation
     * grade, as mne.io.Raw.apply_gradient_compensation does.
     *
     * @param[in] grade   The compensation grade wanted (0 for none).
     *
     * @return Nothing, or why the compensator cannot be made (Format).
     */
    [[nodiscard]] mne::Expected<void> apply_gradient_compensation(int grade);

    //=========================================================================================================
    /**
     * The spans of the annotations from the first sample, as mne.io.Raw.get_annotation_spans: the onsets of
     * @ref annotations count in acquisition time, which includes first_samp / sfreq, while the times of the data
     * (read_raw_segment_times(), an annotation's place in the recording) start at zero at the first sample.
     *
     * @return The onsets and the ends of the annotations in s from the first sample.
     *
     * @since 3.0.0
     */
    std::pair<Eigen::VectorXd, Eigen::VectorXd> get_annotation_spans() const;

public:
    Info info;                         /**< Measurement information. */
    std::int32_t first_samp = -1;      /**< First sample number. */
    std::int32_t last_samp = -1;       /**< Last sample number. */
    Eigen::RowVectorXd cals;           /**< Calibration values. */
    Eigen::MatrixXd proj;              /**< SSP operator to apply to the data. */
    Compensation comp;                 /**< Compensator. */
    std::unique_ptr<RawSource> source; /**< Where read_raw_segment() reads the data from; set by the reader of the file. */
    Annotations annotations;           /**< As mne.io.Raw.annotations: onsets in s of acquisition time (the first sample at first_samp / sfreq), cropped to the data; set by the reader of the file. @since 3.0.0 */
};
} // NAMESPACE

#endif // CORE_RAW_H
