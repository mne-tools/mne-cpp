//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_chpi.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of filter_chpi — cHPI signal removal by notch filtering.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "filter_chpi.h"

#include "iir_filter.h"
#include <mne/base/log.h>
#include <mne/core/info.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINITIONS
//=============================================================================================================

void mne::filter_chpi(MatrixView<double> data,
                      const Info& info,
                      double sfreq,
                      const std::vector<double>& hpiFreqs,
                      const FilterCHPIParams& params)
{
    if (hpiFreqs.empty() || data.empty()) {
        return;
    }

    if (sfreq <= 0.0) {
        Log::warning("filter_chpi: Invalid sampling frequency {} Hz. Skipping.", sfreq);
        return;
    }

    const double dNyquist = sfreq / 2.0;

    if (params.bMegOnly && info.chs.size() != data.extent(0)) {
        Log::warning("filter_chpi: Expected one channel descriptor per row, got {} for {} rows. Skipping.", info.chs.size(), data.extent(0));
        return;
    }

    std::vector<std::vector<IIRBiquad>> notches;
    for (const double freq : hpiFreqs) {
        const double fLow = freq - params.dNotchWidth;
        const double fHigh = freq + params.dNotchWidth;
        if (freq <= 0.0 || fHigh >= dNyquist) {
            Log::warning("filter_chpi: Skipping invalid cHPI frequency {} Hz (Nyquist = {} Hz).", freq, dNyquist);
            continue;
        }
        if (fLow <= 0.0) {
            Log::warning("filter_chpi: Skipping cHPI frequency {} Hz (notch lower edge <= 0 Hz).", freq);
            continue;
        }
        notches.push_back(IIRFilter::designButterworth(params.iFilterOrder, IIRFilter::BandStop, fLow, fHigh, sfreq));
    }
    if (notches.empty()) {
        return;
    }

    // Gather a channel once, keeping the original forward-backward order for each successive notch.
    std::vector<double> samples(data.extent(1));
    bool filtered = false;
    for (std::size_t channel = 0; channel < data.extent(0); ++channel) {
        if (params.bMegOnly && info.chs[channel].kind != FIFFV_MEG_CH) {
            continue;
        }
        for (std::size_t t = 0; t < samples.size(); ++t) {
            samples[t] = data[channel, t];
        }
        for (const auto& sos : notches) {
            IIRFilter::applyZeroPhaseInPlace(samples, sos);
        }
        for (std::size_t t = 0; t < samples.size(); ++t) {
            data[channel, t] = samples[t];
        }
        filtered = true;
    }
    if (!filtered) {
        Log::warning("filter_chpi: No MEG channels found in Info. Nothing to filter.");
    }
}

//=============================================================================================================

void mne::filter_chpi(MatrixView<double> data,
                      const Info& info,
                      double sfreq,
                      const FilterCHPIParams& params)
{
    if (info.hpi_coil_freqs.empty()) {
        Log::warning("filter_chpi: The measurement info has no HPI coil frequencies; pass them explicitly.");
        return;
    }
    const std::vector<double> hpiFreqs(info.hpi_coil_freqs.begin(), info.hpi_coil_freqs.end());
    filter_chpi(data, info, sfreq, hpiFreqs, params);
}
