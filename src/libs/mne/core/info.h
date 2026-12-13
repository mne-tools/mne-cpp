//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     info.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     September 2012
 * @brief    Full FIFF measurement metadata: everything from FIFFB_MEAS / FIFFB_MEAS_INFO needed to interpret a recording.
 *
 * @ref mne::Info is the C++ counterpart of MNE-Python's
 * @c mne.Info dictionary. It collects everything stored under
 * @c FIFFB_MEAS / @c FIFFB_MEAS_INFO of a FIFF file: per-channel
 * descriptors (@ref mne::ChannelInfo via @ref mne::InfoBase), sampling frequency,
 * lowpass / highpass filter cutoffs, line frequency, measurement date,
 * subject info, experimenter, projector list (@ref mne::Projection), CTF
 * software compensation list (@ref mne::Compensation), HPI fit results, the
 * device→head and CTF compensation transforms, the @c FIFFB_ISOTRAK
 * digitization (@ref mne::DigPoint), and the per-channel calibration vectors.
 *
 * Every higher-level container in mne_io (@ref mne::Raw,
 * @ref mne::Evoked, @ref mne::Covariance, @ref mne::EvokedSet) carries a
 * @ref mne::Info so that downstream consumers (filtering, source
 * localization, plotting, BIDS export) can interpret the data without
 * re-reading the file.
 */

#ifndef CORE_INFO_H
#define CORE_INFO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include <mne/base/string_utils.h>
#include "info_base.h"
#include "info_id.h"
#include "channel_info.h"
#include "dig_point_set.h"
#include "compensation.h"
#include "transform.h"
#include "projection.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <string>
#include <vector>
#include <chrono>
#include <memory>
#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The acquisition device of a measurement (FIFFB_DEVICE), the counterpart of info["device_info"] in MNE-Python.
 *
 * @snippet ex_acq_record/main.cpp acq_record_read
 */
struct DeviceInfo
{
    std::string type;   /**< Device type, e.g. the acquisition backend. */
    std::string model;  /**< Device model. */
    std::string serial; /**< Serial number. */
    std::string site;   /**< Site of the device. */

    /** @return true when no field is set; then no FIFFB_DEVICE block is written. */
    bool empty() const
    {
        return type.empty() && model.empty() && serial.empty() && site.empty();
    }
};

//=============================================================================================================
/**
 * @brief Full FIFF measurement info: per-channel descriptors, sampling and filter setup, projectors, compensators, transforms and dig points.
 *
 * Materializes the union of the tags found in @c FIFFB_MEAS /
 * @c FIFFB_MEAS_INFO: @c sfreq, @c lowpass / @c highpass / @c line_freq,
 * @c meas_date, @c experimenter, @c projs (@ref Projection),
 * @c comps (@ref Compensation), @c dig (@ref DigPoint),
 * @c hpi_results / @c hpi_meas, @c dev_head_t / @c ctf_head_t, plus the
 * @ref InfoBase channel / bads / sfreq subset. Drop-in counterpart of
 * @c mne.Info in MNE-Python.
 *
 * @snippet ex_core_api/main.cpp fiff_info_usage
 */
class CORESHARED_EXPORT Info : public InfoBase
{
public:
    //=========================================================================================================
    /**
     * Constructors the fiff measurement file information.
     */
    Info();

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] p_Info  FIFF measurement information which should be copied.
     */
    Info(const Info& p_Info);

    //=========================================================================================================
    /**
     * Sets @c meas_date to a UTC time point, as seconds and microseconds since the Unix epoch.
     *
     * @param[in] time   Measurement start in UTC.
     */
    void set_meas_date(std::chrono::sys_time<std::chrono::microseconds> time)
    {
        const auto seconds = std::chrono::floor<std::chrono::seconds>(time);
        meas_date[0] = static_cast<std::int32_t>(seconds.time_since_epoch().count());
        meas_date[1] = static_cast<std::int32_t>((time - seconds).count());
    }

    //=========================================================================================================
    /**
     * Copy assignment. Every member has value semantics, so the
     * compiler-generated member-wise assignment is correct. It is declared
     * explicitly because declaring a copy constructor and/or a destructor
     * deprecates the implicitly generated one.
     *
     * @param[in] other   Object to assign from.
     *
     * @return reference to this object.
     */
    Info& operator=(const Info& other) = default;

    //=========================================================================================================
    /**
     * Destroys the fiff measurement file information.
     */
    ~Info() override;

    //=========================================================================================================
    /**
     * Initializes FIFF measurement information.
     */
    void clear() override;

    //=========================================================================================================
    /**
     * mne_make_compensator
     *
     * Create a compensation matrix to bring the data from one compensation state to another
     *
     * @param[in] from               compensation in the input data.
     * @param[in] to                 desired compensation in the output.
     * @param[out] ctf_comp          Compensation Matrix.
     * @param[in] exclude_comp_chs   exclude compensation channels from the output (optional).
     *
     * @return true if succeeded, false otherwise.
     */
    bool make_compensator(std::int32_t from, std::int32_t to, Compensation& ctf_comp, bool exclude_comp_chs = false) const;

    //=========================================================================================================
    /**
     * mne_get_current_comp
     *
     * Get the current compensation in effect in the data
     *
     * @return the current compensation.
     */
    std::int32_t get_current_comp();

    //=========================================================================================================
    /**
     * mne_make_projector_info
     *
     * Make a SSP operator using the meas info
     *
     * @param[out] proj      The projection operator to apply to the data.
     *
     * @return nproj - How many items in the projector.
     */
    inline std::int32_t make_projector(Eigen::MatrixXd& proj) const;

    //=========================================================================================================
    /**
     * mne_make_projector_info
     *
     * Make a SSP operator using the meas info
     *
     * @param[out] proj      The projection operator to apply to the data.
     * @param[in] p_chNames   List of channels to include in the projection matrix.
     *
     * @return nproj - How many items in the projector.
     */
    inline std::int32_t make_projector(Eigen::MatrixXd& proj, const StringList& p_chNames) const;

    //=========================================================================================================
    /**
     * fiff_pick_info
     *
     * Pick desired channels from measurement info
     *
     * @param[in] sel    List of channels to select.
     *
     * @return Info modified according to sel.
     */
    Info pick_info(const Eigen::RowVectorXi& sel = Eigen::RowVectorXi()) const;

    //=========================================================================================================
    /**
     * Renames channels as mne.rename_channels(info, mapping) / inst.rename_channels(mapping): in the channel
     * descriptors, ch_names, the bad channels and the channel names of the projectors.
     *
     * @param[in] mapping   Old name to new name.
     *
     * @return Nothing, or why not (a channel that does not exist, names no longer unique); then the info is
     *         unchanged.
     *
     * @since 3.0.0
     */
    Expected<void> rename_channels(const std::map<std::string, std::string>& mapping);

    //=========================================================================================================
    /**
     * Changes channel types as inst.set_channel_types(mapping): the kind, the unit (its multiplier reset when the
     * unit changes) and the coil type (FIFFV_COIL_EEG for "eeg", "seeg", "ecog" and "dbs", the fNIRS coils for
     * their types, none else) of each channel, as MNE-Python's tables.
     *
     * @param[in] mapping   Channel name to channel type ("eeg", "eog", "ecg", "emg", "misc", "stim", "seeg", ...).
     *
     * @return Nothing, or why not (an unknown channel or type, a channel of a projector that would change its kind);
     *         then the info is unchanged.
     *
     * @since 3.0.0
     */
    Expected<void> set_channel_types(const std::map<std::string, std::string>& mapping);

    //=========================================================================================================
    /**
     * Set the current compensation value in the channel info structures
     *
     * @param[in] value  compensation value.
     */
    inline void set_current_comp(std::int32_t value);

    //=========================================================================================================
    /**
     * mne_set_current_comp
     *
     * Consider taking the member function of set_current_comp(std::int32_t value),
     * when compensation should be applied to the channels of Info
     *
     * Set the current compensation value in the channel info structures
     *
     * @param[in] listChannelInfo    fiff channel info list.
     * @param[in] value  compensation value.
     *
     * @return the current compensation.
     */
    static std::vector<ChannelInfo> set_current_comp(std::vector<ChannelInfo>& listChannelInfo, std::int32_t value);

    //=========================================================================================================
    /**
     * Prints class contents.
     */
    void print() const;

private:
    //=========================================================================================================
    /**
     * function this_comp = make_compensator(info,kind)
     *
     * Create a compensation matrix to bring the data from one compensation state to another
     *
     * @param[in] kind               Compensation in the input data.
     * @param[out] this_comp              Compensation Matrix.
     *
     * @return true if succeeded, false otherwise.
     */
    bool make_compensator(std::int32_t kind, Eigen::MatrixXd& this_comp) const;

public:                                //Public because it's a mne struct
    InfoId file_id;                    /**< File ID. */
    std::int32_t meas_date[2];         /**< Measurement date. */
    float sfreq;                       /**< Sample frequency. */
    float linefreq;                    /**< Power line frequency. */
    float highpass;                    /**< Highpass frequency. */
    float lowpass;                     /**< Lowpass frequency. */
    int proj_id;                       /**< Project ID. */
    std::string proj_name;             /**< Project name. */
    std::string xplotter_layout;       /**< xplotter layout tag. */
    std::string experimenter;          /**< Experimenter name. */
    std::string description;           /**< (Textual) Description of an object.*/
    std::string utc_offset;            /**< UTC offset of related meas_date (sHH:MM).*/
    std::int32_t gantry_angle;         /**< Tilt angle of the dewar in degrees.*/
    Transform dev_ctf_t;               /**< Device to CTF coordinate transformation. */
    DigPointSet dig;                   /**< The digitization points. */
    Transform dig_trans;               /**< Digitizer coordinate transformation. */
    std::vector<Projection> projs;     /**< List of available SSP projectors. */
    std::vector<Compensation> comps;   /**< List of available CTF software compensators. */
    std::string acq_pars;              /**< Acquisition parameters. */
    std::string acq_stim;              /**< Acquisition stimulus information. */
    std::vector<float> hpi_coil_freqs; /**< Excitation frequencies of the HPI coils in Hz, in coil order. Empty when the file contains no HPI measurement block. */
    DeviceInfo device_info;            /**< Acquisition device; empty if unknown. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline std::int32_t Info::make_projector(Eigen::MatrixXd& proj) const
{
    return Projection::make_projector(this->projs, this->ch_names, proj, this->bads);
}

//=============================================================================================================

inline std::int32_t Info::make_projector(Eigen::MatrixXd& proj, const StringList& p_chNames) const
{
    return Projection::make_projector(this->projs, p_chNames, proj, this->bads);
}

//=============================================================================================================

inline void Info::set_current_comp(std::int32_t value)
{
    this->chs = set_current_comp(this->chs, value);
}
} // NAMESPACE

#endif // CORE_INFO_H
