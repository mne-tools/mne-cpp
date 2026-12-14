//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_gradient_remover.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    GradientRemover and remove_fmri_gradient_artifact() against MNE-Python.
 *
 * The expected values were generated with MNE-Python 1.13.2 (data/make_gradient_oracle.py, gradient_oracle.json):
 * mne.preprocessing.GradientRemover (TR spacing, corrected data, templates, detrended epochs) with four windows, two
 * of them on TR onsets that jitter by a sample (tr_tol=1), and mne.preprocessing.remove_fmri_gradient_artifact on a
 * RawArray with a bad EEG channel and a stimulus channel, both of a closed-form recording of 4 EEG channels with a
 * gradient artifact 100 times larger than the EEG that this test builds sample by sample as the generator does.
 * Closed form: with a window of three TRs on each side the corrected interior TRs are the detrended EEG to a small
 * fraction of the artifact.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/core/channel_info.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/dsp/artifacts/gradient_remover.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;

namespace
{

JSONDocument read_oracle()
{
    std::ifstream in(GRADIENT_ORACLE_FILE);
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

std::vector<Index> onsets_of(const JSONValue& value)
{
    std::vector<Index> out;
    for (const JSONValue& onset : value.to_array()) {
        out.push_back(static_cast<Index>(onset.to_integer()));
    }
    return out;
}

/** The recording of make_gradient_oracle.py: EEG plus the artifact of the TR that holds a sample. */
MatrixXd recording(const std::vector<Index>& onsets, Index nTimes, Index spacing, double sfreq, bool withArtifact = true)
{
    constexpr double PI = std::numbers::pi;
    MatrixXd data(4, nTimes);
    for (Index c = 0; c < 4; ++c) {
        const double ch = static_cast<double>(c);
        for (Index i = 0; i < nTimes; ++i) {
            const double t = static_cast<double>(i);
            data(c, i) = 20e-6 * std::sin(2.0 * PI * 10.3 * t / sfreq + ch) + 8e-6 * std::sin(2.0 * PI * 3.7 * t / sfreq + 0.5 * ch) + 1e-8 * ch * t;
        }
    }
    if (!withArtifact) {
        return data;
    }
    for (std::size_t k = 0; k < onsets.size(); ++k) {
        Index stop = onsets[k] + spacing;
        if (k + 1 < onsets.size()) {
            stop = std::min(stop, onsets[k + 1]);
        }
        for (Index c = 0; c < 4; ++c) {
            const double ch = static_cast<double>(c);
            for (Index i = onsets[k]; i < stop; ++i) {
                const double s = static_cast<double>(i - onsets[k]);
                data(c, i) += (2e-3 + 4e-4 * ch) * ((2.0 * s / static_cast<double>(spacing - 1) - 1.0) * 0.6 + 0.4 * std::sin(2.0 * PI * 31.0 * s / sfreq + ch) * std::cos(2.0 * PI * 7.0 * s / sfreq));
            }
        }
    }
    return data;
}

/** The largest difference of every step-th column of @p actual from the oracle's rows, relative to their largest value. */
double relative_error(const MatrixXd& actual, const JSONValue& expected, Index step)
{
    const JSONArray& rows = expected.to_array();
    if (static_cast<Index>(rows.size()) != actual.rows()) {
        return 1e30;
    }
    double largest = 0.0;
    double error = 0.0;
    for (Index r = 0; r < actual.rows(); ++r) {
        const JSONArray& values = rows.at(static_cast<std::size_t>(r)).to_array();
        if (static_cast<Index>(values.size()) != (actual.cols() + step - 1) / step) {
            return 1e30;
        }
        for (std::size_t k = 0; k < values.size(); ++k) {
            largest = std::max(largest, std::abs(values.at(k).to_double()));
            error = std::max(error, std::abs(actual(r, static_cast<Index>(k) * step) - values.at(k).to_double()));
        }
    }
    return largest > 0.0 ? error / largest : error;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestDspGradientRemover
 *
 * @brief Tests the average artifact subtraction of the fMRI gradient artifact against MNE-Python.
 */
class TestDspGradientRemover
{
public:
    void initTestCase();
    void testRemover();
    void testRawChannels();
    void testArtifactRemoved();
    void testRefused();

private:
    JSONDocument m_oracle;
    Index m_nTimes = 0;
    Index m_spacing = 0;
    Index m_step = 1;
    double m_sfreq = 0.0;
};

//=============================================================================================================

void TestDspGradientRemover::initTestCase()
{
    m_oracle = read_oracle();
    m_nTimes = static_cast<Index>(m_oracle["n_times"].to_integer());
    m_spacing = static_cast<Index>(m_oracle["spacing"].to_integer());
    m_step = static_cast<Index>(m_oracle["step"].to_integer());
    m_sfreq = m_oracle["sfreq"].to_double();
    MNE_VERIFY(m_nTimes > 0 && m_spacing > 0);
}

//=============================================================================================================

void TestDspGradientRemover::testRemover()
{
    int compared = 0;
    for (const JSONValue& entry : m_oracle["cases"].to_array()) {
        const std::vector<Index> onsets = onsets_of(entry["tr_onsets"]);
        const MatrixXd data = recording(onsets, m_nTimes, m_spacing, m_sfreq);
        const JSONArray& window = entry["window"].to_array();
        const GradientTemplateWindow templateWindow{static_cast<int>(window.at(0).to_integer()), static_cast<int>(window.at(1).to_integer())};
        const Expected<GradientRemover> remover = GradientRemover::create(data, onsets, templateWindow, static_cast<int>(entry["tr_tol"].to_integer()));
        MNE_VERIFY2(remover.has_value(), remover ? "" : remover.error().what());
        MNE_COMPARE(static_cast<std::int64_t>(remover->trSpacing()), entry["tr_spacing"].to_integer());
        MNE_COMPARE(remover->trCount(), static_cast<int>(onsets.size()));
        MNE_COMPARE(remover->channelCount(), Index{4});
        const double corrected = relative_error(remover->correct(), entry["corrected"], m_step);
        double templates = 0.0;
        for (const int n : {0, 5, 19}) {
            templates = std::max(templates, relative_error(*remover->trTemplate(n), entry["templates"][std::to_string(n)], m_step));
        }
        const double detrended = relative_error(*remover->detrendedTr(5), entry["detrended_5"], m_step);
        std::printf("%s: corrected %.2e, templates %.2e, detrended %.2e of the largest\n", entry["name"].to_std_string().c_str(), corrected, templates, detrended);
        MNE_VERIFY(corrected < 1e-8);
        MNE_VERIFY(templates < 1e-8);
        MNE_VERIFY(detrended < 1e-8);
        // A corrected TR is its detrended epoch minus its template
        MNE_VERIFY((*remover->correctedTr(5) - (*remover->detrendedTr(5) - *remover->trTemplate(5))).cwiseAbs().maxCoeff() == 0.0);
        ++compared;
    }
    MNE_COMPARE(compared, 4);
}

//=============================================================================================================

void TestDspGradientRemover::testRawChannels()
{
    // remove_fmri_gradient_artifact on four EEG channels (EEG 2 bad) and a stimulus channel: the good EEG is corrected
    const JSONValue& raw = m_oracle["raw"];
    const std::vector<Index> onsets = onsets_of(m_oracle["cases"].to_array().at(0)["tr_onsets"]);
    MatrixXd data(5, m_nTimes);
    data.topRows(4) = recording(onsets, m_nTimes, m_spacing, m_sfreq);
    data.row(4).setZero();
    for (const Index onset : onsets) {
        data(4, onset) = 1.0;
    }
    Info info;
    const JSONArray& names = raw["ch_names"].to_array();
    for (std::size_t k = 0; k < names.size(); ++k) {
        ChannelInfo channel;
        channel.kind = k < 4 ? FIFFV_EEG_CH : FIFFV_STIM_CH;
        channel.ch_name = names.at(k).to_std_string();
        info.chs.push_back(channel);
        info.ch_names.push_back(channel.ch_name);
    }
    info.nchan = static_cast<int>(names.size());
    info.bads = {raw["bads"].to_array().at(0).to_std_string()};
    const MatrixXd before = data;
    const Expected<void> removed = remove_fmri_gradient_artifact(data, info, onsets, {4, 4}, static_cast<int>(raw["tr_tol"].to_integer()));
    MNE_VERIFY2(removed.has_value(), removed ? "" : removed.error().what());
    const double error = relative_error(data, raw["data"], m_step);
    std::printf("raw: %.2e of the largest; the bad EEG 2 and the stimulus channel unchanged\n", error);
    MNE_VERIFY(error < 1e-8);
    MNE_VERIFY(data.row(1) == before.row(1) && data.row(4) == before.row(4));
    MNE_VERIFY(data.row(0) != before.row(0));
}

//=============================================================================================================

void TestDspGradientRemover::testArtifactRemoved()
{
    // Even TRs (no jitter), three TRs on each side: in the interior TRs the corrected data is the detrended EEG
    std::vector<Index> onsets;
    for (Index k = 0; k < 20; ++k) {
        onsets.push_back(10 + k * m_spacing);
    }
    const MatrixXd data = recording(onsets, m_nTimes, m_spacing, m_sfreq);
    const MatrixXd clean = recording(onsets, m_nTimes, m_spacing, m_sfreq, false);
    const GradientRemover remover = GradientRemover::create(data, onsets, {3, 3}).value();
    const MatrixXd corrected = remover.correct();
    // The detrended EEG of a TR (the corrected epoch is detrended)
    const GradientRemover cleanTrs = GradientRemover::create(clean, onsets, {3, 3}).value();
    double artifact = 0.0;
    double residual = 0.0;
    for (int n = 3; n < 17; ++n) {
        const Index start = onsets[static_cast<std::size_t>(n)];
        const MatrixXd eeg = *cleanTrs.detrendedTr(n);
        artifact = std::max(artifact, (data.middleCols(start, m_spacing) - clean.middleCols(start, m_spacing)).cwiseAbs().maxCoeff());
        residual = std::max(residual, (corrected.middleCols(start, m_spacing) - eeg).cwiseAbs().maxCoeff());
    }
    std::printf("artifact up to %.3e V, left after correction %.3e V (%.4f %%)\n", artifact, residual, 100.0 * residual / artifact);
    MNE_VERIFY(residual < 0.01 * artifact);
    // The first TRs have no template: their corrected epoch is the detrended one and keeps the artifact
    MNE_VERIFY(remover.trTemplate(0)->cwiseAbs().maxCoeff() == 0.0);
}

//=============================================================================================================

void TestDspGradientRemover::testRefused()
{
    const std::vector<Index> onsets = onsets_of(m_oracle["cases"].to_array().at(0)["tr_onsets"]);
    const MatrixXd data = recording(onsets, m_nTimes, m_spacing, m_sfreq);
    // An empty or negative window, a negative tolerance
    MNE_COMPARE(GradientRemover::create(data, onsets, {0, 0}).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(GradientRemover::create(data, onsets, {-1, 4}).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(GradientRemover::create(data, onsets, {4, 4}, -1).error().code, ErrorCode::InvalidArgument);
    // Jittered onsets without tolerance; a single TR; onsets out of order or before the data (MNE-Python would read
    // a negative onset from the end of the data)
    MNE_COMPARE(GradientRemover::create(data, onsets, {4, 4}, 0).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(GradientRemover::create(data, {10}).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(GradientRemover::create(data, {260, 10, 510}).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(GradientRemover::create(data, {-240, 10, 260}).error().code, ErrorCode::InvalidArgument);
    // The last TR does not fit into the data
    MNE_COMPARE(GradientRemover::create(data.leftCols(onsets.back() + 100), onsets, {4, 4}, 1).error().code, ErrorCode::InvalidArgument);
    // A TR out of range
    const GradientRemover remover = GradientRemover::create(data, onsets, {4, 4}, 1).value();
    MNE_COMPARE(remover.trData(20).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(remover.trTemplate(-1).error().code, ErrorCode::InvalidArgument);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestDspGradientRemover, MNE_TEST(testRemover), MNE_TEST(testRawChannels), MNE_TEST(testArtifactRemoved), MNE_TEST(testRefused))
