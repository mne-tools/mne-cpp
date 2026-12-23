//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     epochs.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of @ref mne::EpochData and @ref mne::Epochs.
 *
 * Reads event-locked epochs from a @ref mne::Raw with peak-to-peak rejection, corrects their baseline and
 * averages them (per event category into an @ref mne::EvokedSet), and cuts continuous data matrices into
 * fixed-length epochs. Parity with @c mne.Epochs and @c mne.make_fixed_length_epochs.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "epochs.h"
#include "channel_name.h"
#include "constants.h"
#include "evoked.h"
#include "evoked_set.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/math/numerics.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <numeric>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL FUNCTIONS
//=============================================================================================================

namespace
{

/**
 * @brief Per-channel peak-to-peak check record used internally by Epochs::checkForArtifact.
 */
struct ArtifactRejectionData
{
    bool bRejected = false;  /**< Set when the channel's peak-to-peak range exceeds dThreshold. */
    Eigen::RowVectorXd data; /**< One channel of the epoch. */
    double dThreshold = 0.0; /**< Peak-to-peak limit for the channel type. */
    std::string sChName;     /**< Channel name. */
};

/**
 * Per-channel worker of Epochs::checkForArtifact: flags the channel when its peak-to-peak range exceeds the threshold.
 *
 * @param[in, out] inputData     The channel data and threshold; bRejected is set on output.
 */
void checkChThreshold(ArtifactRejectionData& inputData)
{
    RowVectorXd temp = inputData.data;

    double min = temp.minCoeff();
    double max = temp.maxCoeff();

    // Peak to Peak
    double pp = max - min;

    if (std::fabs(pp) > inputData.dThreshold) {
        inputData.bRejected = true;
    } else {
        inputData.bRejected = false;
    }
}


// Subtracts the per-channel mean over the baseline columns [iBase0, iBase1] (inclusive); a window outside the epoch
// is skipped.
void applyEpochBaseline(MatrixXd& matEpoch, int iBase0, int iBase1)
{
    if (iBase0 > iBase1 || iBase0 < 0 || iBase1 >= matEpoch.cols())
        return;
    const int nBaseSamp = iBase1 - iBase0 + 1;
    // Per-channel baseline mean
    VectorXd baseline = matEpoch.block(0, iBase0, matEpoch.rows(), nBaseSamp).rowwise().mean();
    matEpoch.colwise() -= baseline;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::vector<EpochData> Epochs::makeFixedLengthEpochs(const MatrixXd& matData,
                                                     double dSFreq,
                                                     double dDuration,
                                                     double dOverlap,
                                                     bool bDropLast)
{
    std::vector<EpochData> epochs;

    if (matData.size() == 0 || dSFreq <= 0.0 || dDuration <= 0.0) {
        mne::Log::warning("[Epochs::makeFixedLengthEpochs] Invalid input parameters.");
        return epochs;
    }

    if (dOverlap >= dDuration) {
        mne::Log::warning("[Epochs::makeFixedLengthEpochs] Overlap must be less than duration.");
        return epochs;
    }

    const int nCh = static_cast<int>(matData.rows());
    const int nTimes = static_cast<int>(matData.cols());
    const int epochSamples = static_cast<int>(std::round(dDuration * dSFreq));
    const int stepSamples = static_cast<int>(std::round((dDuration - dOverlap) * dSFreq));

    if (epochSamples <= 0 || stepSamples <= 0)
        return epochs;

    int start = 0;
    while (start + epochSamples <= nTimes) {
        EpochData epoch;
        epoch.data = matData.block(0, start, nCh, epochSamples);
        epoch.tmin = static_cast<double>(start) / dSFreq;
        epoch.tmax = static_cast<double>(start + epochSamples - 1) / dSFreq;
        epochs.push_back(epoch);
        start += stepSamples;
    }

    // Handle remaining samples if not dropping last
    if (!bDropLast && start < nTimes) {
        int remaining = nTimes - start;
        EpochData epoch;
        epoch.data = matData.block(0, start, nCh, remaining);
        epoch.tmin = static_cast<double>(start) / dSFreq;
        epoch.tmax = static_cast<double>(nTimes - 1) / dSFreq;
        epochs.push_back(epoch);
    }

    return epochs;
}

//=============================================================================================================

std::vector<EpochData> Epochs::concatenateEpochs(const std::vector<std::vector<EpochData>>& epochSets)
{
    std::vector<EpochData> result;
    std::size_t total = 0;
    for (const auto& epochSet : epochSets)
        total += epochSet.size();
    result.reserve(total);

    for (const auto& epochSet : epochSets)
        result.insert(result.end(), epochSet.begin(), epochSet.end());

    return result;
}

//=============================================================================================================

Evoked Epochs::averageEpochs(const std::vector<EpochData>& epochs,
                             double dSFreq,
                             const std::string& comment)
{
    Evoked evoked;

    if (epochs.empty()) {
        mne::Log::warning("[Epochs::averageEpochs] Empty epoch list.");
        return evoked;
    }

    const int nCh = static_cast<int>(epochs[0].data.rows());
    const int nTimes = static_cast<int>(epochs[0].data.cols());
    const int nEpochs = static_cast<int>(epochs.size());

    MatrixXd avg = MatrixXd::Zero(nCh, nTimes);

    for (const auto& epoch : epochs) {
        if (epoch.data.rows() != nCh || epoch.data.cols() != nTimes) {
            mne::Log::warning("[Epochs::averageEpochs] Inconsistent epoch dimensions; skipping.");
            continue;
        }
        avg += epoch.data;
    }

    avg /= static_cast<double>(nEpochs);

    // Populate the evoked
    evoked.data = avg;
    evoked.nave = nEpochs;
    evoked.aspect_kind = FIFFV_ASPECT_AVERAGE;
    evoked.comment = comment;

    // Compute times vector from the first epoch
    const double tmin = epochs[0].tmin;
    evoked.first = static_cast<std::int32_t>(std::round(tmin * dSFreq));
    evoked.last = evoked.first + nTimes - 1;

    RowVectorXf times(nTimes);
    for (int i = 0; i < nTimes; ++i)
        times(i) = static_cast<float>(tmin + static_cast<double>(i) / dSFreq);
    evoked.times = times;

    return evoked;
}

//=============================================================================================================

std::vector<MatrixXd> Epochs::toMatrixList(const std::vector<EpochData>& epochs)
{
    std::vector<MatrixXd> result;
    result.reserve(epochs.size());

    for (const auto& epoch : epochs)
        result.push_back(epoch.data);

    return result;
}

//=============================================================================================================

void EpochData::applyBaselineCorrection(const std::pair<float, float>& baseline)
{
    // Times on whole sample offsets: an interpolated float grid puts the stimulus sample just after 0
    const Eigen::Index n = this->data.cols();
    const double step = n > 1 ? (this->tmax - this->tmin) / static_cast<double>(n - 1) : 1.0;
    const double first = std::round(this->tmin / step);
    RowVectorXf times(n);
    for (Eigen::Index i = 0; i < n; ++i)
        times(i) = static_cast<float>((first + static_cast<double>(i)) * step);
    static_assert(!decltype(data)::IsRowMajor);
    Numerics::rescale(MatrixView<double>(data.data(), data.rows(), data.cols()), {times.data(), static_cast<std::size_t>(times.size())}, baseline, "mean");
}

//=============================================================================================================

void EpochData::pick_channels(const RowVectorXi& sel)
{
    if (sel.cols() == 0) {
        Log::warning("EpochData::pick_channels - Warning : No channels were provided.\n");
        return;
    }

    // Reduce data set
    MatrixXd selBlock(1, 1);

    if (selBlock.rows() != sel.cols() || selBlock.cols() != data.cols()) {
        selBlock.resize(sel.cols(), data.cols());
    }

    for (Eigen::Index l = 0; l < sel.cols(); ++l) {
        if (sel(l) <= data.rows()) {
            selBlock.row(l) = data.row(sel(0, l));
        } else {
            Log::warning("Evoked::pick_channels - Warning : Selected channel index out of bound.\n");
        }
    }

    data = selBlock;
}

//=============================================================================================================

Epochs Epochs::readEpochs(const Raw& raw,
                          const MatrixXi& events,
                          float tmin,
                          float tmax,
                          std::int32_t event,
                          const std::map<std::string, double>& mapReject,
                          const StringList& lExcludeChs,
                          const RowVectorXi& picks)
{
    Epochs data;
    data.drop_log.assign(static_cast<std::size_t>(events.rows()), {});

    // Select the desired events; as mne.Epochs, the others are ignored
    std::vector<std::int32_t> selected;
    for (std::int32_t p = 0; p < events.rows(); ++p) {
        if (events(p, 2) == event) {
            selected.push_back(p);
        } else {
            data.drop_log[static_cast<std::size_t>(p)] = {"IGNORED"};
        }
    }
    if (!selected.empty()) {
        Log::info("[Epochs::readEpochs] {} matching events found", selected.size());
    } else {
        Log::warning("[Epochs::readEpochs] No desired events found.");
        return data;
    }

    // If picks are empty, pick all
    RowVectorXi picksNew = picks;
    if (picks.cols() <= 0) {
        picksNew.resize(raw.info.chs.size());
        for (int i = 0; i < std::ssize(raw.info.chs); ++i) {
            picksNew(i) = i;
        }
    }

    std::int32_t dropCount = 0;
    MatrixXd timesDummy;

    for (const std::int32_t p : selected) {
        std::vector<std::string>& log = data.drop_log[static_cast<std::size_t>(p)];
        // Read a data segment; like mne.Epochs: both ends rounded to the nearest sample
        const std::int32_t event_samp = events(p, 0);
        const std::int32_t from = event_samp + static_cast<std::int32_t>(std::lround(tmin * raw.info.sfreq));
        const std::int32_t to = event_samp + static_cast<std::int32_t>(std::lround(tmax * raw.info.sfreq));
        // A window that begins before the data has no data, one that ends after it is too short
        if (from < raw.first_samp) {
            log = {"NO_DATA"};
            continue;
        }
        if (to > raw.last_samp) {
            log = {"TOO_SHORT"};
            continue;
        }

        auto epoch = std::make_shared<EpochData>();
        if (!raw.read_raw_segment(epoch->data, timesDummy, from, to, picksNew)) {
            Log::warning("[Epochs::readEpochs] Can't read the event data segments.");
            log = {"NO_DATA"};
            continue;
        }
        if (!data.empty() && epoch->data.size() != data.back()->data.size()) {
            log = {"TOO_SHORT"};
            continue;
        }
        epoch->event = event;
        epoch->eventSample = event_samp;
        epoch->tmin = tmin;
        epoch->tmax = tmax;
        epoch->rejectReasons = artifactChannels(epoch->data, raw.info, mapReject, lExcludeChs);
        epoch->bReject = !epoch->rejectReasons.empty();
        if (epoch->bReject) {
            Log::info("[Epochs::readEpochs] Reject trial because of channel {}", epoch->rejectReasons.front());
            dropCount++;
        }
        data.push_back(std::move(epoch));
        data.selection.push_back(p);
    }

    Log::info("[Epochs::readEpochs] Read a total of {} epochs of type {} and marked {} for rejection.", data.size(), event, dropCount);

    return data;
}

//=============================================================================================================

Evoked Epochs::average(const Info& info,
                       std::int32_t first,
                       std::int32_t last,
                       VectorXi sel,
                       bool proj) const
{
    Evoked p_evoked;

    Log::info("[Epochs::average] Calculate evoked. ");

    MatrixXd matAverage;

    if (this->size() > 0) {
        matAverage = MatrixXd::Zero(this->at(0)->data.rows(), this->at(0)->data.cols());
    } else {
        p_evoked.aspect_kind = FIFFV_ASPECT_STD_ERR;
        return p_evoked;
    }

    if (sel.size() > 0) {
        p_evoked.nave = sel.size();

        for (Eigen::Index i = 0; i < sel.size(); ++i) {
            matAverage.array() += this->at(static_cast<std::size_t>(sel(i)))->data.array();
        }
    } else {
        p_evoked.nave = static_cast<int>(this->size());

        for (const std::shared_ptr<EpochData>& epoch : *this) {
            matAverage.array() += epoch->data.array();
        }
    }
    matAverage.array() /= p_evoked.nave;

    Log::info("[Epochs::average] {} averages used [done]", p_evoked.nave);

    p_evoked.setInfo(info, proj);

    p_evoked.aspect_kind = FIFFV_ASPECT_AVERAGE;

    p_evoked.first = first;
    p_evoked.last = last;

    // Sample times relative to the event, as in readEpochs (and mne.Epochs.times)
    const long firstSample = std::lround(static_cast<float>(this->front()->tmin) * info.sfreq);
    p_evoked.times.resize(this->front()->data.cols());
    for (Eigen::Index i = 0; i < p_evoked.times.size(); ++i) {
        p_evoked.times[i] = static_cast<float>((firstSample + i) / info.sfreq);
    }

    p_evoked.comment = std::to_string(this->front()->event);

    if (p_evoked.proj.rows() > 0) {
        matAverage = p_evoked.proj * matAverage;
        Log::info("[Epochs::average] SSP projectors applied to the evoked data");
    }

    p_evoked.data = matAverage;

    return p_evoked;
}

//=============================================================================================================

void Epochs::applyBaselineCorrection(const std::pair<float, float>& baseline)
{
    // Run baseline correction
    for (const std::shared_ptr<EpochData>& epoch : *this) {
        epoch->applyBaselineCorrection(baseline);
    }
}

//=============================================================================================================

void Epochs::dropRejected()
{
    const bool indexed = selection.size() == size();
    std::vector<std::shared_ptr<EpochData>> keptEpochs;
    std::vector<int> keptSelection;
    for (std::size_t k = 0; k < size(); ++k) {
        const std::shared_ptr<EpochData>& epoch = (*this)[k];
        if (!epoch->isRejected()) {
            keptEpochs.push_back(epoch);
            if (indexed) {
                keptSelection.push_back(selection[k]);
            }
        } else if (indexed && selection[k] >= 0 && static_cast<std::size_t>(selection[k]) < drop_log.size()) {
            drop_log[static_cast<std::size_t>(selection[k])] = epoch->bUserReject ? std::vector<std::string>{"USER"} : epoch->rejectReasons;
        }
    }
    static_cast<std::vector<std::shared_ptr<EpochData>>&>(*this) = std::move(keptEpochs);
    if (indexed) {
        selection = std::move(keptSelection);
    }
}

//=============================================================================================================

void Epochs::resetIndex()
{
    selection.resize(size());
    std::iota(selection.begin(), selection.end(), 0);
    drop_log.assign(size(), {});
}

//=============================================================================================================

void Epochs::pick_channels(const RowVectorXi& sel)
{
    for (const std::shared_ptr<EpochData>& epoch : *this) {
        epoch->pick_channels(sel);
    }
}

//=============================================================================================================

bool Epochs::checkForArtifact(const MatrixXd& data,
                              const Info& pInfo,
                              const std::map<std::string, double>& mapReject,
                              const StringList& lExcludeChs)
{
    return !artifactChannels(data, pInfo, mapReject, lExcludeChs).empty();
}

//=============================================================================================================

StringList Epochs::artifactChannels(const MatrixXd& data,
                                    const Info& pInfo,
                                    const std::map<std::string, double>& mapReject,
                                    const StringList& lExcludeChs)
{
    StringList offending;
    if (mapReject.empty()) {
        return offending;
    }
    const auto type_of = [](const ChannelInfo& ch) -> const char* {
        if (ch.kind == FIFFV_MEG_CH && ch.unit == FIFF_UNIT_T) {
            return "mag";
        }
        if (ch.kind == FIFFV_MEG_CH && ch.unit == FIFF_UNIT_T_M) {
            return "grad";
        }
        if (ch.kind == FIFFV_EEG_CH) {
            return "eeg";
        }
        if (ch.kind == FIFFV_EOG_CH) {
            return "eog";
        }
        return nullptr;
    };
    // As mne.Epochs(reject=...) reports them: by channel type in the order of the limits, then in channel order
    int checked = 0;
    for (const auto& [type, limit] : mapReject) {
        for (int i = 0; i < std::ssize(pInfo.chs) && i < data.rows(); ++i) {
            const ChannelInfo& ch = pInfo.chs.at(static_cast<std::size_t>(i));
            const char* key = type_of(ch);
            if (key == nullptr || type != key || mne::has_channel(lExcludeChs, ch.ch_name) || mne::has_channel(pInfo.bads, ch.ch_name) || ch.chpos.coil_type == FIFFV_COIL_BABY_REF_MAG || ch.chpos.coil_type == FIFFV_COIL_BABY_REF_MAG2) {
                continue;
            }
            ++checked;
            ArtifactRejectionData channel;
            channel.data = data.row(i);
            channel.dThreshold = limit;
            channel.sChName = ch.ch_name;
            checkChThreshold(channel);
            if (channel.bRejected) {
                offending.push_back(ch.ch_name);
            }
        }
    }
    if (checked == 0) {
        Log::warning("[Epochs::checkForArtifact] No channels found to scan for artifacts. Do not reject. Returning.");
    }
    return offending;
}

//=============================================================================================================

EvokedSet Epochs::averageCategories(const Raw& raw,
                                    const MatrixXi& events,
                                    const std::vector<int>& eventCodes,
                                    const StringList& comments,
                                    float tmin,
                                    float tmax,
                                    const std::map<std::string, double>& mapReject,
                                    const std::pair<float, float>& baseline,
                                    bool proj)
{
    EvokedSet evokedSet;
    evokedSet.info = raw.info;

    float sfreq = raw.info.sfreq;

    bool doBaseline = (baseline.first != baseline.second);

    // Process each category (event code)
    for (int j = 0; j < std::ssize(eventCodes); ++j) {
        int eventCode = eventCodes[j];
        const std::string comment = (j < std::ssize(comments)) ? comments[static_cast<std::size_t>(j)]
                                                               : std::format("cat_{}", eventCode);

        // Read epochs for this event code using the existing readEpochs
        Epochs epochList = Epochs::readEpochs(raw, events,
                                              tmin, tmax,
                                              eventCode,
                                              mapReject);

        if (epochList.empty()) {
            Log::warning("[Epochs::averageCategories] No epochs found for event {} - skipping category.", eventCode);
            continue;
        }

        // Apply baseline correction
        if (doBaseline) {
            epochList.applyBaselineCorrection(baseline);
        }

        // Drop rejected epochs
        epochList.dropRejected();

        if (epochList.empty()) {
            Log::warning("[Epochs::averageCategories] All epochs rejected for event {} - skipping category.", eventCode);
            continue;
        }

        // Compute the average
        int minSamp = static_cast<int>(std::round(tmin * sfreq));
        int maxSamp = static_cast<int>(std::round(tmax * sfreq));

        Evoked evoked = epochList.average(raw.info,
                                          minSamp,
                                          maxSamp,
                                          VectorXi(),
                                          proj);

        evoked.comment = comment;
        evoked.baseline = doBaseline ? baseline : std::pair<float, float>(0.0f, 0.0f);
        evokedSet.evoked.push_back(evoked);
    }

    return evokedSet;
}

//=============================================================================================================

Evoked Epochs::computeAverage(const Raw& raw,
                              const MatrixXi& matEvents,
                              float fTMinS,
                              float fTMaxS,
                              std::int32_t eventType,
                              bool bApplyBaseline,
                              float fTBaselineFromS,
                              float fTBaselineToS,
                              const std::map<std::string, double>& mapReject,
                              const StringList& lExcludeChs,
                              const RowVectorXi& picks)
{
    Epochs lstEpochDataList = Epochs::readEpochs(raw,
                                                 matEvents,
                                                 fTMinS,
                                                 fTMaxS,
                                                 eventType,
                                                 mapReject,
                                                 lExcludeChs,
                                                 picks);

    if (bApplyBaseline) {
        std::pair<float, float> baselinePair(fTBaselineFromS, fTBaselineToS);
        lstEpochDataList.applyBaselineCorrection(baselinePair);
    }

    if (!mapReject.empty()) {
        lstEpochDataList.dropRejected();
    }

    if (lstEpochDataList.empty())
        return Evoked();

    const std::int32_t first = static_cast<std::int32_t>(std::lround(fTMinS * raw.info.sfreq));
    Evoked evoked = lstEpochDataList.average(raw.info,
                                             first,
                                             first + static_cast<std::int32_t>(lstEpochDataList.front()->data.cols()) - 1);
    evoked.baseline = bApplyBaseline ? std::pair<float, float>(fTBaselineFromS, fTBaselineToS)
                                     : std::pair<float, float>(0.0f, 0.0f);
    return evoked;
}

//=============================================================================================================

std::vector<EpochData> Epochs::extractEpochs(const MatrixXd& matData,
                                             const std::vector<int>& eventSamples,
                                             double dSFreq,
                                             double dTmin,
                                             double dTmax,
                                             const std::optional<std::pair<double, double>>& baseline,
                                             double dReject,
                                             const std::vector<int>& eventCodes)
{
    std::vector<EpochData> epochs;

    if (matData.size() == 0 || eventSamples.empty())
        return epochs;
    if (dSFreq <= 0.0) {
        Log::warning("Epochs::extractEpochs: invalid sampling frequency.");
        return epochs;
    }

    const int nSamp = static_cast<int>(matData.cols());
    const int nCh = static_cast<int>(matData.rows());

    // Convert time to sample offsets
    const int iOffset0 = static_cast<int>(std::round(dTmin * dSFreq));
    const int iOffset1 = static_cast<int>(std::round(dTmax * dSFreq));
    const int epochLen = iOffset1 - iOffset0 + 1;

    if (epochLen <= 0) {
        Log::warning("Epochs::extractEpochs: tmax must be > tmin.");
        return epochs;
    }

    // Baseline window sample indices within the epoch (0-based)
    const int iBase0 = baseline ? static_cast<int>(std::round((baseline->first - dTmin) * dSFreq)) : 0;
    const int iBase1 = baseline ? static_cast<int>(std::round((baseline->second - dTmin) * dSFreq)) : -1;

    const bool bHaveCodes = (eventCodes.size() == eventSamples.size());

    for (int ev = 0; ev < std::ssize(eventSamples); ++ev) {
        const int evSamp = eventSamples[ev];
        const int s0 = evSamp + iOffset0;
        const int s1 = evSamp + iOffset1;

        // Skip if epoch extends outside the recording
        if (s0 < 0 || s1 >= nSamp)
            continue;

        EpochData epoch;
        epoch.data = matData.block(0, s0, nCh, epochLen);
        epoch.tmin = static_cast<float>(dTmin);
        epoch.tmax = static_cast<float>(dTmax);
        epoch.event = bHaveCodes ? eventCodes[ev] : 1;
        epoch.eventSample = evSamp;
        epoch.bReject = false;

        // Baseline correction
        if (baseline) {
            applyEpochBaseline(epoch.data, iBase0, iBase1);
        }

        // Amplitude rejection: peak-to-peak per channel
        if (dReject > 0.0) {
            for (int ch = 0; ch < nCh; ++ch) {
                const RowVectorXd row = epoch.data.row(ch);
                double ptp = row.maxCoeff() - row.minCoeff();
                if (ptp > dReject) {
                    epoch.bReject = true;
                    break;
                }
            }
        }

        epochs.push_back(epoch);
    }

    return epochs;
}

//=============================================================================================================

MatrixXd Epochs::averageData(const std::vector<EpochData>& epochs)
{
    MatrixXd result;
    int nGood = 0;

    for (const EpochData& ep : epochs) {
        if (ep.bReject)
            continue;
        if (result.size() == 0) {
            result = ep.data;
        } else {
            if (ep.data.rows() != result.rows() || ep.data.cols() != result.cols()) {
                Log::warning("Epochs::averageData: epoch dimension mismatch, skipping.");
                continue;
            }
            result += ep.data;
        }
        ++nGood;
    }

    if (nGood > 1)
        result /= static_cast<double>(nGood);
    return result;
}

//=============================================================================================================

std::vector<EpochData> Epochs::rejectMarked(const std::vector<EpochData>& epochs)
{
    std::vector<EpochData> good;
    good.reserve(epochs.size());
    for (const EpochData& ep : epochs) {
        if (!ep.bReject)
            good.push_back(ep);
    }
    return good;
}
