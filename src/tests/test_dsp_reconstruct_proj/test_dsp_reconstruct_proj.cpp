//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_reconstruct_proj.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    reconstruct_proj() against MNE-Python.
 *
 * The expected values were generated with MNE-Python 1.13.2 (data/make_reconstruct_proj_oracle.py,
 * reconstruct_proj_oracle.json): mne.Evoked.reconstruct_proj of the 'Left Auditory' response of the sample data with
 * all projectors (accurate, origin fitted to the head shape), with the first PCA projector only and with the average
 * EEG reference only (fast, origin (0, 0, 0.04) m), through the reference forward solution of the sample data
 * (rank estimated, rank "info", and given ranks with the three PCA projectors), and of two seconds of sample_audvis_trunc_raw.fif and its
 * epochs of the left-ear tones. mne.io.Raw.reconstruct_proj and mne.Epochs.reconstruct_proj of MNE-Python 1.13.2
 * raise AttributeError (they write to self.data, which only Evoked has); the oracle of the raw data and of every epoch
 * is mne.EvokedArray(data, info).reconstruct_proj(), what those two are meant to compute, and the generator records
 * that they raise. With a forward solution the oracle corrects two errors of MNE-Python 1.13.2, whose deviation the
 * generator records: it forms the field covariance from the float32 gain matrix (its rounding, amplified by the
 * inversion through about 300 singular values, moves the result by a few percent), and a rank dict adds the ranks of
 * channel types that are not reconstructed (rank=dict(meg=60, eeg=20) inverts the MEG through 80). Placement: the channels reconstructed are the good MEG and EEG channels of the kinds the
 * projectors touch, the bad channels are only projected, and the origin "auto" is the sphere MNE-Python fits.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/epochs.h>
#include <mne/core/evoked.h>
#include <mne/core/info.h>
#include <mne/core/projection.h>
#include <mne/core/raw.h>
#include <mne/dsp/projection_reconstruction.h>
#include <mne/dsp/sss/maxwell_filter.h>
#include <mne/fwd/forward.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::Vector3d;

namespace
{

JSONDocument read_oracle()
{
    std::ifstream in(RECONSTRUCT_PROJ_ORACLE_FILE);
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

std::filesystem::path sample_dir()
{
    return mne::executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data" / "MEG" / "sample";
}

/** The largest deviation of @p data at the oracle's columns from the oracle's values of epoch @p epoch, relative to
 *  the largest oracle value of the channel's kind (MEG gradiometers, magnetometers, EEG), and of the root mean
 *  squares. */
double worst_deviation(const MatrixXd& data, const Info& info, const JSONValue& summary, const JSONValue& columns, std::size_t epoch, std::string* where)
{
    const JSONArray& samples = summary["samples"].to_array()[epoch].to_array();
    const JSONArray& rms = summary["rms"].to_array()[epoch].to_array();
    auto kind_of = [&info](Index k) {
        const ChannelInfo& ch = info.chs[k];
        return ch.kind == FIFFV_EEG_CH ? 2 : (ch.unit == FIFF_UNIT_T_M ? 0 : (ch.kind == FIFFV_MEG_CH ? 1 : 3));
    };
    double scale[4] = {0.0, 0.0, 0.0, 0.0};
    for (Index k = 0; k < data.rows(); ++k) {
        for (const JSONValue& value : samples[k].to_array()) {
            scale[kind_of(k)] = std::max(scale[kind_of(k)], std::abs(value.to_double()));
        }
    }
    double worst = 0.0;
    for (Index k = 0; k < data.rows(); ++k) {
        const double s = scale[kind_of(k)] > 0.0 ? scale[kind_of(k)] : 1.0;
        const JSONArray& row = samples[k].to_array();
        for (std::size_t c = 0; c < row.size(); ++c) {
            const double deviation = std::abs(data(k, columns.to_array()[c].to_integer()) - row[c].to_double()) / s;
            if (deviation > worst) {
                worst = deviation;
                *where = std::format("{} column {}", info.ch_names[k], c);
            }
        }
        const double actual_rms = std::sqrt(data.row(k).squaredNorm() / static_cast<double>(data.cols()));
        const double deviation = std::abs(actual_rms - rms[k].to_double()) / s;
        if (deviation > worst) {
            worst = deviation;
            *where = std::format("{} rms", info.ch_names[k]);
        }
    }
    return worst;
}

/** The projector of @p info whose description is @p desc. */
Projection projector(const Info& info, std::string_view desc)
{
    return *std::ranges::find_if(info.projs, [desc](const Projection& p) { return p.desc == desc; });
}

std::vector<bool> active_flags(const Info& info)
{
    std::vector<bool> flags;
    for (const Projection& proj : info.projs) {
        flags.push_back(proj.active);
    }
    return flags;
}

std::vector<bool> oracle_flags(const JSONValue& active)
{
    std::vector<bool> flags;
    for (const JSONValue& value : active.to_array()) {
        flags.push_back(value.to_bool());
    }
    return flags;
}

// Relative to the largest value of a channel kind; the series of MNE-Python are interpolated from a table, these
// are summed exactly
constexpr double kTolerance = 1e-6;

} // namespace

class TestDspReconstructProj
{
private:
    JSONDocument m_oracle;
    Evoked m_evoked;

public:
    void initTestCase()
    {
        m_oracle = read_oracle();
        MNE_VERIFY(m_oracle.is_object());
        const std::filesystem::path ave = sample_dir() / "sample_audvis-ave.fif";
        Expected<Evoked> plain = read_evoked(ave, std::string("Left Auditory"), {}, false);
        MNE_VERIFY(plain.has_value());
        // baseline=(None, 0)
        Expected<Evoked> evoked = read_evoked(ave, std::string("Left Auditory"), std::make_pair(plain->times(0), 0.0f), false);
        MNE_VERIFY(evoked.has_value());
        m_evoked = *evoked;
        MNE_COMPARE(m_evoked.info.ch_names, m_oracle["ch_names"].to_array().to_string_list());
    }

    void testOrigin()
    {
        // The origin "auto": the sphere fitted to the head shape, in the head frame
        const Expected<std::pair<double, Vector3d>> sphere = fit_sphere_to_headshape(m_evoked.info);
        MNE_VERIFY(sphere.has_value());
        const JSONArray& expected = m_oracle["origin_auto"].to_array();
        for (int i = 0; i < 3; ++i) {
            MNE_VERIFY2(std::abs(sphere->second(i) - expected[i].to_double()) < 1e-6, std::format("origin {}: {} vs {}", i, sphere->second(i), expected[i].to_double()));
        }
    }

    void testEvoked()
    {
        for (const char* name : {"evoked_all", "evoked_pca1", "evoked_eeg_fast"}) {
            const JSONValue& c = m_oracle["cases"][name];
            Evoked evoked = m_evoked;
            std::string where;
            const double before = worst_deviation(evoked.data, evoked.info, c["before"], c["columns"], 0, &where);
            MNE_VERIFY2(before < 1e-6, std::format("{} before: {} at {}", name, before, where));

            std::optional<std::vector<Projection>> projs;
            if (!c["projs"].to_array().empty()) {
                projs = std::vector<Projection>{projector(evoked.info, c["projs"].to_array()[0].to_string())};
            }
            std::optional<Vector3d> origin;
            if (!c["origin"].to_array().empty()) {
                const JSONArray& o = c["origin"].to_array();
                origin = Vector3d(o[0].to_double(), o[1].to_double(), o[2].to_double());
            }
            const MatrixXd unchanged = evoked.data;
            const Expected<std::vector<std::string>> channels = reconstruct_proj(evoked, projs, c["mode"].to_string() == "fast", origin);
            MNE_VERIFY2(channels.has_value(), channels ? std::string() : channels.error().what());

            const double after = worst_deviation(evoked.data, evoked.info, c["after"], c["columns"], 0, &where);
            MNE_VERIFY2(after < kTolerance, std::format("{} after: {} at {}", name, after, where));
            MNE_COMPARE(active_flags(evoked.info), oracle_flags(c["active"]));

            // Placement: which channels are reconstructed
            Index meg = 0;
            Index eeg = 0;
            for (const ChannelInfo& ch : evoked.info.chs) {
                const bool good = !std::ranges::contains(evoked.info.bads, ch.ch_name);
                meg += good && ch.kind == FIFFV_MEG_CH;
                eeg += good && ch.kind == FIFFV_EEG_CH;
            }
            const std::string mode = name;
            const Index expected = mode == "evoked_all" ? meg + eeg : (mode == "evoked_pca1" ? meg : eeg);
            MNE_COMPARE(static_cast<Index>(channels->size()), expected);
            for (const std::string& bad : evoked.info.bads) {
                MNE_VERIFY(!std::ranges::contains(*channels, bad));
            }
            if (mode == "evoked_pca1") {
                // The EEG and the stimulus channels are untouched: the first PCA projector covers the magnetometers
                for (Index k = 0; k < evoked.data.rows(); ++k) {
                    if (evoked.info.chs[k].kind != FIFFV_MEG_CH) {
                        MNE_VERIFY(evoked.data.row(k) == unchanged.row(k));
                    }
                }
            }
        }
    }

    void testForward()
    {
        // The reference forward solution of the sample data (channels named "MEG0113", matched as the sample's "MEG 0113")
        const Expected<Forward> forward = Forward::read(mne::executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data" / "Result" / "ref-sample_audvis-meg-eeg-oct-6-fwd.fif");
        MNE_VERIFY(forward.has_value());
        for (const char* name : {"evoked_forward", "evoked_forward_info", "evoked_forward_given"}) {
            const JSONValue& c = m_oracle["cases"][name];
            Evoked evoked = m_evoked;
            std::optional<std::vector<Projection>> projs;
            if (!c["projs"].to_array().empty()) {
                std::vector<Projection> chosen;
                for (const JSONValue& desc : c["projs"].to_array()) {
                    chosen.push_back(projector(evoked.info, desc.to_string()));
                }
                projs = chosen;
            }
            ReconstructionRank rank;
            if (c["rank"].is_object()) {
                for (const auto& [type, value] : c["rank"].to_object()) {
                    rank.ranks[std::string(type)] = static_cast<int>(value.to_integer());
                }
            } else {
                rank.from_info = c["rank"].to_string() == "info";
            }
            const Expected<std::vector<std::string>> channels = reconstruct_proj(evoked, *forward, projs, rank);
            MNE_VERIFY2(channels.has_value(), channels ? std::string() : channels.error().what());
            std::string where;
            const double after = worst_deviation(evoked.data, evoked.info, c["after"], c["columns"], 0, &where);
            MNE_VERIFY2(after < kTolerance, std::format("{} after: {} at {}", name, after, where));
            MNE_COMPARE(active_flags(evoked.info), oracle_flags(c["active"]));
        }

        // A rank above the channels of its type, a channel the forward solution lacks
        Evoked evoked = m_evoked;
        ReconstructionRank tooHigh;
        tooHigh.ranks["eeg"] = 100;
        MNE_COMPARE(reconstruct_proj(evoked, *forward, std::nullopt, tooHigh).error().code, ErrorCode::InvalidArgument);
        Forward partial = *forward;
        partial.sol.row_names[0] = "MEG9999";
        evoked = m_evoked;
        MNE_COMPARE(reconstruct_proj(evoked, partial).error().code, ErrorCode::InvalidArgument);
    }

    void testRawAndEpochs()
    {
        Expected<Raw> opened = read_raw_fif(sample_dir() / "sample_audvis_trunc_raw.fif");
        MNE_VERIFY(opened.has_value());
        Raw& raw = *opened;
        raw.proj = MatrixXd();

        const JSONValue& r = m_oracle["cases"]["raw_all"];
        MNE_VERIFY(r["mne_python_raw_raises"].to_bool());
        const auto first = static_cast<std::int32_t>(r["first_samp"].to_integer());
        const auto n_times = static_cast<std::int32_t>(r["n_times"].to_integer());
        MatrixXd data;
        MatrixXd times;
        MNE_VERIFY(raw.read_raw_segment(data, times, first, first + n_times - 1));
        Info info = raw.info;
        std::string where;
        const double before = worst_deviation(data, info, r["before"], r["columns"], 0, &where);
        MNE_VERIFY2(before < 1e-6, std::format("raw before: {} at {}", before, where));
        const Expected<std::vector<std::string>> channels = reconstruct_proj(info, data);
        MNE_VERIFY2(channels.has_value(), channels ? std::string() : channels.error().what());
        const double after = worst_deviation(data, info, r["after"], r["columns"], 0, &where);
        MNE_VERIFY2(after < kTolerance, std::format("raw after: {} at {}", after, where));
        MNE_COMPARE(active_flags(info), oracle_flags(r["active"]));

        // The epochs of the left-ear tones from -0.1 to 0.3 s
        const JSONValue& e = m_oracle["cases"]["epochs_all"];
        MNE_VERIFY(e["mne_python_epochs_raises"].to_bool());
        const auto start = static_cast<std::int32_t>(std::lround(-0.1 * raw.info.sfreq));
        const auto stop = static_cast<std::int32_t>(std::lround(0.3 * raw.info.sfreq));
        Epochs epochs;
        for (const JSONValue& event : e["events"].to_array()) {
            auto epoch = std::make_shared<EpochData>();
            const auto sample = static_cast<std::int32_t>(event.to_array()[0].to_integer());
            MNE_VERIFY(raw.read_raw_segment(epoch->data, times, sample + start, sample + stop));
            epochs.push_back(epoch);
        }
        MNE_COMPARE(epochs.size(), std::size_t(2));
        Info epochs_info = raw.info;
        const Expected<std::vector<std::string>> reconstructed = reconstruct_proj(epochs, epochs_info);
        MNE_VERIFY(reconstructed.has_value());
        MNE_COMPARE(*reconstructed, *channels);
        for (std::size_t k = 0; k < epochs.size(); ++k) {
            const double deviation = worst_deviation(epochs[k]->data, epochs_info, e["after"], e["columns"], k, &where);
            MNE_VERIFY2(deviation < kTolerance, std::format("epoch {}: {} at {}", k, deviation, where));
        }
    }

    void testRefused()
    {
        Evoked evoked = m_evoked;
        MatrixXd short_data = evoked.data.topRows(10);
        MNE_COMPARE(reconstruct_proj(evoked.info, short_data).error().code, ErrorCode::InvalidArgument);
        // A projector that is not one of the info
        Projection foreign = evoked.info.projs.front();
        foreign.desc = "not attached";
        MNE_COMPARE(reconstruct_proj(evoked, std::vector<Projection>{foreign}).error().code, ErrorCode::InvalidArgument);
        // Nothing to do: no projectors, or an empty selection
        const MatrixXd before = evoked.data;
        MNE_VERIFY(reconstruct_proj(evoked, std::vector<Projection>{}).value().empty());
        MNE_VERIFY(evoked.data == before);
        Info none = evoked.info;
        none.projs.clear();
        MatrixXd data = before;
        MNE_VERIFY(reconstruct_proj(none, data).value().empty());
        MNE_VERIFY(data == before);
    }
};

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestDspReconstructProj, MNE_TEST(testOrigin), MNE_TEST(testEvoked), MNE_TEST(testForward), MNE_TEST(testRawAndEpochs), MNE_TEST(testRefused))
