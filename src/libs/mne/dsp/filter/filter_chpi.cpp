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
using namespace Eigen;

//=============================================================================================================
// STATIC HELPERS
//=============================================================================================================

/**
 * @brief Collect indices of MEG channels from info.
 */
static std::vector<int> megChannelIndices(const Info& info)
{
    std::vector<int> indices;
    for (int i = 0; i < std::ssize(info.chs); ++i) {
        if (info.chs[i].kind == FIFFV_MEG_CH) {
            indices.push_back(i);
        }
    }
    return indices;
}

//=============================================================================================================
// DEFINITIONS
//=============================================================================================================

void mne::filter_chpi(MatrixXd& data,
                      const Info& info,
                      double sfreq,
                      const std::vector<double>& hpiFreqs,
                      const FilterCHPIParams& params)
{
    if (hpiFreqs.empty()) {
        return;
    }

    if (sfreq <= 0.0) {
        Log::warning("filter_chpi: Invalid sampling frequency {} Hz. Skipping.", sfreq);
        return;
    }

    const double dNyquist = sfreq / 2.0;

    // Collect valid frequencies
    std::vector<double> validFreqs;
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
        validFreqs.push_back(freq);
    }

    if (validFreqs.empty()) {
        return;
    }

    if (params.bMegOnly) {
        // Filter only MEG channels
        const std::vector<int> megIdx = megChannelIndices(info);
        if (megIdx.empty()) {
            Log::warning("filter_chpi: No MEG channels found in Info. Nothing to filter.");
            return;
        }

        // Extract MEG submatrix
        MatrixXd megData(megIdx.size(), data.cols());
        for (int i = 0; i < std::ssize(megIdx); ++i) {
            megData.row(i) = data.row(megIdx[i]);
        }

        // Apply notch filters sequentially
        for (const double freq : validFreqs) {
            const double fLow = freq - params.dNotchWidth;
            const double fHigh = freq + params.dNotchWidth;

            std::vector<IIRBiquad> sos = IIRFilter::designButterworth(
                params.iFilterOrder, IIRFilter::BandStop, fLow, fHigh, sfreq);

            megData = IIRFilter::applyZeroPhaseMatrix(megData, sos);
        }

        // Write back
        for (int i = 0; i < std::ssize(megIdx); ++i) {
            data.row(megIdx[i]) = megData.row(i);
        }
    } else {
        // Filter all channels
        for (const double freq : validFreqs) {
            const double fLow = freq - params.dNotchWidth;
            const double fHigh = freq + params.dNotchWidth;

            std::vector<IIRBiquad> sos = IIRFilter::designButterworth(
                params.iFilterOrder, IIRFilter::BandStop, fLow, fHigh, sfreq);

            data = IIRFilter::applyZeroPhaseMatrix(data, sos);
        }
    }
}

//=============================================================================================================

void mne::filter_chpi(MatrixXd& data,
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
