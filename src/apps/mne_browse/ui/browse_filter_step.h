//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_filter_step.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Filter step of MNE Browse: the parameters of browse.filter applied to a filter, its form (band,
 *           design, application, notch and the characteristics computed from the designed filter) and the report of
 *           browse.filter.response.
 */

#ifndef MNE_BROWSE_FILTER_STEP_H
#define MNE_BROWSE_FILTER_STEP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/dsp/dsp.h>
#include <mne/dsp/raw_filter.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class BrowseSession;

//=============================================================================================================
/**
 * @return The JSON schema of the parameters of browse.filter: the band and its edges, the design family and its
 *         parameters, the application (phase), the notch and whether the filter is on.
 *
 * @since 3.0.0
 */
JSONObject browse_filter_parameters();

//=============================================================================================================
/**
 * Applies the parameters of browse.filter to @p filter: "band" moves the edges to the band type (keeping those that
 * fit), "highpass" and "lowpass" set the edges (MNE-Python's l_freq and h_freq, highpass above lowpass a
 * band-stop), the design and notch parameters set those of the filter; a change of family or notch method without a
 * phase keeps the causality (zero phase stays zero phase, a causal FIR becomes a causal IIR and back). Without
 * "active" any change turns the filter on.
 *
 * @param[in] filter    The filter before.
 * @param[in] params    The parameters.
 * @param[in] sfreq     The sampling frequency, for the default edges of a new band.
 *
 * @return The filter, or the error of an unknown family, phase, window or notch method.
 *
 * @since 3.0.0
 */
Expected<RawFilter> apply_browse_filter_params(const RawFilter& filter, const JSONObject& params, double sfreq);

//=============================================================================================================
/**
 * @return A warning before designing a band or notch FIR longer than the recording or a processing block.
 *         Estimates only: the actual design, its validity and its warnings remain those of design_raw_filter().
 * @since 3.0.0
 */
[[nodiscard]] std::string browse_filter_warning(const RawFilter& filter, double sfreq, int samples);

//=============================================================================================================
/**
 * @return The design and characteristics of the session's filter for browse.filter.response: the filter as stored
 *         (raw_filter_json()), for the band filter and the notch their design, band specification, length or order,
 *         -3 dB and -6 dB frequencies, ripple, attenuation, delay, causality, stability and warnings, and the gain of
 *         the cascade at the edges and line frequencies.
 *
 * @param[in] session   The session.
 *
 * @since 3.0.0
 */
JSONObject browse_filter_report(const BrowseSession& session);

//=============================================================================================================
/**
 * @return The band filter's design in a few words, e.g. "FIR Hamming, 1983 taps, zero phase" or "IIR butter 4,
 *         causal"; empty without a band filter or if it cannot be realised.
 *
 * @param[in] sfreq    The sampling frequency.
 * @param[in] filter   The filter.
 *
 * @since 3.0.0
 */
std::string browse_filter_summary(double sfreq, const RawFilter& filter);

//=============================================================================================================
/**
 * Adds the fields of the Filter step to @p form: Band (type, edges, transitions), Design (family and only its
 * parameters, each with unit and meaning), Application (phase, on), Notch, and Characteristics computed from the
 * designed filter, with the warnings and @p error.
 *
 * @param[in, out] form      The form.
 * @param[in]      session   The session.
 * @param[in]      error     Why the last change could not be made; empty for none.
 *
 * @since 3.0.0
 */
void add_filter_form(viz::SettingsForm& form, const BrowseSession& session, const std::string& error);

//=============================================================================================================
/**
 * @return The parameters of browse.filter for the change of the field @p key of the Filter step to @p value; none if
 *         it is not one of its editable fields. Switching a parameter from automatic to given (the "*_mode" and
 *         "transitions" fields) gives it the value the automatic rule has now, so the design stays the same.
 *
 * @param[in] key       The field, "filter.*".
 * @param[in] value     The new value.
 * @param[in] session   The session, for the values of the automatic rules.
 *
 * @since 3.0.0
 */
std::optional<JSONObject> filter_form_params(const std::string& key, const std::optional<viz::SettingValue>& value, const BrowseSession& session);

} // namespace mne

#endif // MNE_BROWSE_FILTER_STEP_H
