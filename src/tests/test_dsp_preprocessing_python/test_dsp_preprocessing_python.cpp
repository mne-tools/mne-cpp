//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_preprocessing_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Editing, annotating, SSP and bad-channel interpolation of the MNE sample data against MNE-Python.
 *
 * The expected values were generated with MNE-Python 1.13 (data/make_preprocessing_oracle.py) on the first 30 s of
 * sample_audvis_raw.fif (60 s for the projectors). Compared are mne.io.Raw.get_channel_types, Raw.pick,
 * Raw.pick_types, Raw.pick_channels, Raw.crop, Raw.rename_channels (mne.rename_channels), Raw.set_channel_types,
 * Raw.drop_channels, Raw.reorder_channels, Raw.rescale, Raw.add_channels, Raw.append, Raw.set_meas_date,
 * Raw.crop_by_annotations, Raw.set_annotations, Raw.add_proj, Raw.del_proj, Raw.load_bad_channels,
 * mne.preprocessing.annotate_nan, mne.preprocessing.annotate_break, mne.preprocessing.create_ecg_epochs and
 * create_eog_epochs, mne.preprocessing.find_bad_channels_lof, mne.preprocessing.fix_stim_artifact,
 * mne.preprocessing.annotate_muscle_zscore (ch_type), mne.preprocessing.compute_average_dev_head_t and
 * annotate_movement, mne.chpi.read_head_pos, write_head_pos and head_pos_to_trans_rot_t,
 * mne.preprocessing.compute_proj_ecg and compute_proj_eog (as the SSP tutorial: n_grad=1, n_mag=1, n_eeg=1,
 * reject=None; the events and the projectors, equal up to their sign) and Raw.interpolate_bads (EEG: the spherical
 * spline matrix and the interpolated channels).
 *
 * What lands where (D45): the ECG projectors peak on the channels MNE-Python's peak on, the EOG ones on frontal
 * sensors; the bad EEG 053 is interpolated from its neighbours with the weights of MNE-Python; the LOF finds the
 * frontal EEG 001, EEG 004 and EEG 009 (blinks) and the gradiometer MEG 1032 as MNE-Python does.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/scoped_log_capture.h"

#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/annotations.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/projection.h>
#include <mne/core/raw.h>
#include <mne/dsp/artifacts/annotate_artifact.h>
#include <mne/dsp/artifacts/artifact_detector.h>
#include <mne/dsp/artifacts/bad_channels_lof.h>
#include <mne/dsp/artifacts/stim_artifact.h>
#include <mne/dsp/channel_interpolation.h>
#include <mne/core/epochs.h>
#include <mne/dsp/raw_editing.h>
#include <mne/dsp/sss/movement_compensation.h>
#include <mne/io/raw_reader.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <algorithm>
#include <map>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixX3d;
using Eigen::MatrixXd;
using Eigen::MatrixXi;
using Eigen::RowVectorXi;
using Eigen::VectorXd;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

VectorXd vector_of(const JSONValue& values)
{
    const JSONArray& array = values.to_array();
    VectorXd vector(static_cast<Index>(array.size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        vector(static_cast<Index>(i)) = array[i].to_double();
    }
    return vector;
}

StringList strings_of(const JSONValue& values)
{
    StringList strings;
    for (const JSONValue& value : values.to_array()) {
        strings.emplace_back(value.to_std_string());
    }
    return strings;
}

std::vector<int> ints_of(const JSONValue& values)
{
    std::vector<int> ints;
    for (const JSONValue& value : values.to_array()) {
        ints.push_back(static_cast<int>(value.to_integer()));
    }
    return ints;
}

/** The largest relative deviation of @p data from the statistics of the oracle (as test_dsp_filter_python). */
double deviation(const MatrixXd& data, const JSONValue& expected, int stride)
{
    const JSONArray& shape = expected["shape"].to_array();
    if (data.rows() != shape[0].to_integer() || data.cols() != shape[1].to_integer()) {
        return std::numeric_limits<double>::infinity();
    }
    const VectorXd sums = vector_of(expected["sum"]);
    const VectorXd squares = vector_of(expected["sum_squares"]);
    double worst = 0.0;
    for (Index r = 0; r < data.rows(); ++r) {
        const double scale = std::sqrt(squares(r) * static_cast<double>(data.cols()));
        worst = std::max(worst, std::abs(data.row(r).sum() - sums(r)) / scale);
        worst = std::max(worst, std::abs(data.row(r).squaredNorm() / squares(r) - 1.0));
        const VectorXd trace = vector_of(expected["traces"][static_cast<std::size_t>(r)]);
        const double largest = trace.cwiseAbs().maxCoeff();
        for (Index i = 0; i < trace.size(); ++i) {
            worst = std::max(worst, std::abs(data(r, i * stride) - trace(i)) / largest);
        }
    }
    return worst;
}

/** The annotations against the oracle's: onsets and durations within @p tolerance s, the descriptions and channels. */
bool same_annotations(const Annotations& annotations, const JSONValue& expected, double tolerance = 1e-9)
{
    const VectorXd onsets = vector_of(expected["onset"]);
    const VectorXd durations = vector_of(expected["duration"]);
    const StringList descriptions = strings_of(expected["description"]);
    if (static_cast<Index>(annotations.size()) != onsets.size()) {
        return false;
    }
    for (std::size_t k = 0; k < annotations.size(); ++k) {
        const Annotation& a = annotations[k];
        if (std::abs(a.onset - onsets(static_cast<Index>(k))) > tolerance || std::abs(a.duration - durations(static_cast<Index>(k))) > tolerance ||
            a.description != descriptions[k] || a.ch_names != strings_of(expected["ch_names"][k])) {
            return false;
        }
    }
    return true;
}

std::filesystem::path sample_raw()
{
    return resource_path("data") / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif";
}

} // namespace

//=============================================================================================================
/**
 * @brief Raw editing, annotations, SSP and interpolation of mne_core and mne_dsp against MNE-Python.
 */
class TestDspPreprocessingPython
{
public:
    void initTestCase()
    {
        m_oracle = read_json(std::filesystem::path(DATA_DIR) / "preprocessing_oracle.json");
        MNE_VERIFY(m_oracle.is_object());
        m_raw = read_raw(sample_raw()).value();
        m_first = static_cast<int>(m_oracle["raw"]["first_samp"].to_integer());
        const int nTimes = static_cast<int>(m_oracle["raw"]["n_times"].to_integer());
        MatrixXd times;
        MNE_VERIFY(m_raw.read_raw_segment(m_data, times, m_first, m_first + nTimes - 1));
        m_info = m_raw.info;
        m_sfreq = m_info.sfreq;
        m_stride = static_cast<int>(m_oracle["stride"].to_integer());
        MNE_COMPARE(m_info.bads, strings_of(m_oracle["raw"]["bads"]));
        MNE_COMPARE(m_info.meas_date[0], static_cast<std::int32_t>(m_oracle["raw"]["meas_date"][0].to_integer()));
        MNE_COMPARE(m_info.meas_date[1], static_cast<std::int32_t>(m_oracle["raw"]["meas_date"][1].to_integer()));
        m_picks = info_pick(m_info, strings_of(m_oracle["picks"]));
    }

    void getChannelTypes_matchesMnePython()
    {
        // raw.get_channel_types(): the type of every channel
        const StringList expected = strings_of(m_oracle["channel_types"]);
        MNE_COMPARE(static_cast<std::size_t>(m_info.nchan), expected.size());
        for (int k = 0; k < m_info.nchan; ++k) {
            MNE_COMPARE(m_info.channel_type(k), expected[static_cast<std::size_t>(k)]);
        }
    }

    void pick_matchesMnePython()
    {
        // raw.pick(types), raw.pick(names), raw.pick_types(...) (bads excluded) and raw.pick_channels(names, ordered)
        const JSONValue& expected = m_oracle["pick"];
        const struct
        {
            const char* key;
            StringList picks;
            bool exclude_bads;
        } cases[] = {{"eeg_eog", {"eeg", "eog"}, false},
                     {"names", {"EEG 003", "MEG 0111"}, false},
                     {"meg", {"meg"}, false},
                     {"data", {"data"}, false},
                     {"types_grad", {"grad"}, true},
                     {"types_mag_eog", {"mag", "eog"}, true},
                     {"channels", {"EEG 003", "MEG 0111", "MEG 2443"}, false}};
        for (const auto& pick : cases) {
            Expected<RowVectorXi> sel = m_info.pick(pick.picks, pick.exclude_bads);
            MNE_VERIFY2(sel.has_value(), pick.key);
            Info info = m_info;
            MatrixXd data = m_data;
            MNE_VERIFY(pick_raw(info, data, *sel).has_value());
            MNE_COMPARE(info.ch_names, strings_of(expected[pick.key]));
            MNE_COMPARE(data.rows(), static_cast<Index>(info.nchan));
            MNE_VERIFY(data.row(0) == m_data.row(m_info.channelIndex(info.ch_names.front())));
        }
        MNE_VERIFY(!m_info.pick({"eeg", "EEG 001"}).has_value());
        MNE_VERIFY(!m_info.pick({"EEG 999"}).has_value());
        MNE_VERIFY(!m_info.pick({"csd"}).has_value());
        Info info = m_info;
        MatrixXd data = m_data;
        MNE_VERIFY(!pick_raw(info, data, RowVectorXi()).has_value());
        MNE_VERIFY(!pick_raw(info, data, RowVectorXi::Constant(1, 9999)).has_value());
        MatrixXd shortData = m_data.topRows(3);
        MNE_VERIFY(!pick_raw(info, shortData, RowVectorXi::Zero(1)).has_value());
    }

    void crop_matchesMnePython()
    {
        // raw.crop(tmin=2.5, tmax=7.5) with and without include_tmax
        for (const bool include : {true, false}) {
            MatrixXd data = m_data;
            int first = m_first;
            Annotations annotations;
            annotations.append(0.5, 1.0, "BAD_before");
            annotations.append(7.0, 3.0, "BAD_over");
            MNE_VERIFY(crop_raw(data, first, m_sfreq, 2.5, 7.5, include, &annotations).has_value());
            const JSONValue& expected = m_oracle["crop"][include ? "include" : "exclude"];
            MNE_COMPARE(first, static_cast<int>(expected["first_samp"].to_integer()));
            MNE_COMPARE(data.cols(), static_cast<Index>(expected["n_times"].to_integer()));
            const double error = deviation(rows(data, m_picks), expected["data"], m_stride);
            MNE_VERIFY2(error < 1e-12, std::format("crop: {}", error));
            // The annotations within the span stay, from its first sample
            MNE_COMPARE(annotations.size(), std::size_t(1));
            MNE_VERIFY(std::abs(annotations[0].onset - (7.0 - static_cast<double>(first - m_first) / m_sfreq)) < 1e-12);
        }
        MatrixXd data = m_data;
        int first = m_first;
        MNE_VERIFY(!crop_raw(data, first, m_sfreq, 8.0, 2.0).has_value());
        MNE_VERIFY(!crop_raw(data, first, m_sfreq, -1.0, 2.0).has_value());
        MNE_VERIFY(!crop_raw(data, first, m_sfreq, 0.0, 100.0).has_value());
        MNE_VERIFY(crop_raw(data, first, m_sfreq, 29.0).has_value());
        MNE_COMPARE(first + static_cast<int>(data.cols()), m_first + static_cast<int>(m_data.cols()));
    }

    void renameAndSetChannelTypes_matchMnePython()
    {
        // raw.rename_channels(mapping): channels, bads and the channels of the projectors
        Info info = m_info;
        MNE_VERIFY(info.rename_channels({{"MEG 0111", "M0111"}, {"MEG 2443", "BAD2443"}, {"EEG 001", "Fp1"}}).has_value());
        const JSONValue& renamed = m_oracle["rename"];
        MNE_COMPARE(info.ch_names, strings_of(renamed["ch_names"]));
        MNE_COMPARE(info.bads, strings_of(renamed["bads"]));
        for (std::size_t p = 0; p < info.projs.size(); ++p) {
            MNE_COMPARE(info.projs[p].data.col_names, strings_of(renamed["proj_col_names"][p]));
        }
        MNE_COMPARE(info.chs[static_cast<std::size_t>(info.channelIndex("Fp1"))].ch_name, std::string("Fp1"));
        MNE_VERIFY(!info.rename_channels({{"MEG 9999", "X"}}).has_value());
        MNE_VERIFY(!info.rename_channels({{"MEG 0113", "MEG 0112"}}).has_value());
        MNE_COMPARE(info.ch_names, strings_of(renamed["ch_names"]));

        // raw.set_channel_types(mapping): kind, unit, unit multiplier, coil type and the type read back
        info = m_info;
        std::map<std::string, std::string> mapping;
        for (const auto& [name, type] : m_oracle["set_channel_types"]["mapping"].to_object()) {
            mapping[std::string(name)] = type.to_std_string();
        }
        MNE_VERIFY(info.set_channel_types(mapping).has_value());
        for (const auto& [name, expected] : m_oracle["set_channel_types"]["channels"].to_object()) {
            const int index = info.channelIndex(std::string(name));
            const ChannelInfo& ch = info.chs[static_cast<std::size_t>(index)];
            MNE_COMPARE(ch.kind, static_cast<int>(expected["kind"].to_integer()));
            MNE_COMPARE(ch.unit, static_cast<int>(expected["unit"].to_integer()));
            MNE_COMPARE(ch.unit_mul, static_cast<int>(expected["unit_mul"].to_integer()));
            MNE_COMPARE(ch.chpos.coil_type, static_cast<int>(expected["coil_type"].to_integer()));
            MNE_COMPARE(info.channel_type(index), expected["type"].to_std_string());
        }
        MNE_VERIFY(!info.set_channel_types({{"EEG 005", "brain"}}).has_value());
        MNE_VERIFY(!info.set_channel_types({{"EEG 999", "eeg"}}).has_value());
        // A channel of a projector keeps its kind
        MNE_VERIFY(!info.set_channel_types({{"MEG 0111", "misc"}}).has_value());
    }

    void dropReorderRescaleAdd_matchMnePython()
    {
        // raw.drop_channels
        Info info = m_info;
        MatrixXd data = m_data;
        MNE_VERIFY(drop_channels(info, data, {"EEG 053", "STI 001", "MEG 0111"}).has_value());
        MNE_COMPARE(info.ch_names, strings_of(m_oracle["drop"]["ch_names"]));
        MNE_COMPARE(info.bads, strings_of(m_oracle["drop"]["bads"]));
        MNE_COMPARE(data.rows(), static_cast<Index>(info.nchan));
        MNE_VERIFY(!drop_channels(info, data, {"EEG 053"}).has_value());

        // raw.reorder_channels
        info = m_info;
        data = m_data;
        MNE_VERIFY(reorder_channels(info, data, strings_of(m_oracle["reorder"]["order"])).has_value());
        MNE_COMPARE(info.ch_names, strings_of(m_oracle["reorder"]["ch_names"]));
        double error = deviation(data, m_oracle["reorder"]["data"], m_stride);
        MNE_VERIFY2(error < 1e-12, std::format("reorder_channels: {}", error));
        MNE_VERIFY(!reorder_channels(info, data, {"EEG 003", "EEG 003"}).has_value());
        MNE_VERIFY(!reorder_channels(info, data, {"EEG 999"}).has_value());

        // raw.rescale
        info = m_info;
        data = m_data;
        MNE_VERIFY(pick_raw(info, data, m_picks).has_value());
        std::map<std::string, double> scalings;
        for (const auto& [type, factor] : m_oracle["rescale"]["scalings"].to_object()) {
            scalings[std::string(type)] = factor.to_double();
        }
        MNE_VERIFY(rescale_channels(info, data, scalings).has_value());
        error = deviation(data, m_oracle["rescale"]["data"], m_stride);
        MNE_VERIFY2(error < 1e-12, std::format("rescale: {}", error));
        MNE_VERIFY(!rescale_channels(info, data, {{"hbo", 2.0}}).has_value());

        // raw.add_channels
        Info first = m_info;
        MatrixXd firstData = m_data;
        MNE_VERIFY(pick_raw(first, firstData, info_pick(m_info, {"MEG 0111", "MEG 0112"})).has_value());
        Info second = m_info;
        MatrixXd secondData = m_data;
        MNE_VERIFY(pick_raw(second, secondData, info_pick(m_info, {"EEG 001", "EOG 061"})).has_value());
        MNE_VERIFY(add_channels(first, firstData, second, secondData).has_value());
        MNE_COMPARE(first.ch_names, strings_of(m_oracle["add_channels"]["ch_names"]));
        error = deviation(firstData, m_oracle["add_channels"]["data"], m_stride);
        MNE_VERIFY2(error < 1e-12, std::format("add_channels: {}", error));
        MNE_VERIFY(!add_channels(first, firstData, second, secondData).has_value());
        MatrixXd shorter = secondData.leftCols(10);
        Info other = second;
        MNE_VERIFY(other.rename_channels({{"EEG 001", "E1"}, {"EOG 061", "E2"}}).has_value());
        MNE_VERIFY(!add_channels(first, firstData, other, shorter).has_value());
    }

    void appendAndMeasDate_matchMnePython()
    {
        // raw.crop(0, 5).append(raw.crop(10, 15)): the samples and the boundary annotations
        MatrixXd head = m_data;
        int headFirst = m_first;
        MNE_VERIFY(crop_raw(head, headFirst, m_sfreq, 0.0, 5.0).has_value());
        MatrixXd tail = m_data;
        int tailFirst = m_first;
        MNE_VERIFY(crop_raw(tail, tailFirst, m_sfreq, 10.0, 15.0).has_value());
        Annotations annotations;
        MNE_VERIFY(append_raw(head, tail, m_sfreq, &annotations).has_value());
        const JSONValue& expected = m_oracle["append"];
        MNE_COMPARE(headFirst, static_cast<int>(expected["first_samp"].to_integer()));
        MNE_COMPARE(head.cols(), static_cast<Index>(expected["n_times"].to_integer()));
        MNE_VERIFY(same_annotations(annotations, expected["annotations"]));
        const double error = deviation(rows(head, m_picks), expected["data"], m_stride);
        MNE_VERIFY2(error < 1e-12, std::format("append: {}", error));
        MNE_VERIFY(!append_raw(head, tail.topRows(3), m_sfreq).has_value());

        // raw.set_meas_date((seconds, microseconds))
        Info info = m_info;
        const auto expectedDate = ints_of(m_oracle["set_meas_date"]["meas_date"]);
        info.set_meas_date(std::chrono::sys_time<std::chrono::microseconds>(std::chrono::seconds(expectedDate[0]) + std::chrono::microseconds(expectedDate[1])));
        MNE_COMPARE(info.meas_date[0], expectedDate[0]);
        MNE_COMPARE(info.meas_date[1], expectedDate[1]);
    }

    void annotations_matchMnePython()
    {
        // raw.crop_by_annotations()
        Annotations annotations;
        const JSONValue& given = m_oracle["annotations"];
        for (std::size_t k = 0; k < given["onset"].to_array().size(); ++k) {
            annotations.append(given["onset"][k].to_double(), given["duration"][k].to_double(), given["description"][k].to_std_string());
        }
        Expected<std::vector<std::pair<Index, Index>>> spans = crop_by_annotations(annotations, m_sfreq, m_data.cols());
        MNE_VERIFY(spans.has_value());
        const JSONArray& crops = m_oracle["crop_by_annotations"].to_array();
        MNE_COMPARE(spans->size(), crops.size());
        for (std::size_t k = 0; k < crops.size(); ++k) {
            MNE_COMPARE(m_first + static_cast<int>((*spans)[k].first), static_cast<int>(crops[k]["first_samp"].to_integer()));
            MNE_COMPARE((*spans)[k].second - (*spans)[k].first + 1, static_cast<Index>(crops[k]["n_times"].to_integer()));
        }
        Annotations outside;
        outside.append(40.0, 1.0, "BAD_late");
        MNE_VERIFY(!crop_by_annotations(outside, m_sfreq, m_data.cols()).has_value());

        // mne.preprocessing.annotate_nan
        MatrixXd data = rows(m_data, m_picks);
        const double nan = std::numeric_limits<double>::quiet_NaN();
        data.row(1).segment(100, 150).setConstant(nan);
        data.row(3).tail(40).setConstant(nan);
        data.row(0).head(10).setConstant(nan);
        data(0, 500) = nan;
        Info info = m_info;
        MatrixXd all = m_data;
        MNE_VERIFY(pick_raw(info, all, m_picks).has_value());
        MNE_VERIFY(same_annotations(annotate_nan(data, info, m_sfreq), m_oracle["annotate_nan"]));

        // mne.preprocessing.annotate_break on events with a gap and on annotations
        const JSONValue& breaks = m_oracle["annotate_break"];
        const JSONArray& rowsOfEvents = breaks["events"].to_array();
        MatrixXi events(static_cast<Index>(rowsOfEvents.size()), 3);
        for (std::size_t e = 0; e < rowsOfEvents.size(); ++e) {
            for (std::size_t j = 0; j < 3; ++j) {
                events(static_cast<Index>(e), static_cast<Index>(j)) = static_cast<int>(rowsOfEvents[e][j].to_integer());
            }
        }
        Expected<Annotations> found = annotate_break({}, events, m_sfreq, m_first, m_data.cols(), 5.0, 1.0, 1.0);
        MNE_VERIFY(found.has_value() && same_annotations(*found, breaks["events_breaks"]));
        found = annotate_break(annotations, {}, m_sfreq, m_first, m_data.cols(), 3.0, 0.5, 0.5);
        MNE_VERIFY(found.has_value() && same_annotations(*found, breaks["annotation_breaks"]));
        MNE_VERIFY(!annotate_break(annotations, {}, m_sfreq, m_first, m_data.cols(), 1.0, 0.5, 0.5).has_value());
        Annotations bad;
        bad.append(1.0, 1.0, "BAD_only");
        MNE_VERIFY(!annotate_break(bad, {}, m_sfreq, m_first, m_data.cols()).has_value());
    }

    void computeProjEcgEog_matchesMnePython()
    {
        // compute_proj_ecg / compute_proj_eog(raw, n_grad=1, n_mag=1, n_eeg=1, reject=None) on 60 s
        const JSONValue& ssp = m_oracle["ssp"];
        const int first = static_cast<int>(ssp["first_samp"].to_integer());
        MatrixXd data;
        MatrixXd times;
        MNE_VERIFY(m_raw.read_raw_segment(data, times, first, first + static_cast<int>(ssp["n_times"].to_integer()) - 1));
        for (const bool ecg : {true, false}) {
            ArtifactProjectionParams params = ecg ? ArtifactProjectionParams::ecg() : ArtifactProjectionParams::eog();
            params.nGrad = 1;
            params.nMag = 1;
            params.nEeg = 1;
            params.dGradReject = 0.0;
            params.dMagReject = 0.0;
            params.dEegReject = 0.0;
            params.dEogReject = 0.0;
            const JSONValue& expected = ssp[ecg ? "ecg" : "eog"];
            // The events: find_ecg_events / find_eog_events
            std::vector<int> found = ecg ? ArtifactDetector::detectEcg(data, m_info, m_sfreq) : ArtifactDetector::detectEog(data, m_info, m_sfreq);
            for (int& sample : found) {
                sample += first;
            }
            MNE_COMPARE(found, ints_of(expected["events"]));
            const std::vector<Projection> projs = ecg ? ArtifactDetector::computeProjEcg(data, m_info, m_sfreq, params)
                                                      : ArtifactDetector::computeProjEog(data, m_info, m_sfreq, params);
            const std::size_t existing = static_cast<std::size_t>(ssp["n_projs"].to_integer());
            const JSONArray& expectedProjs = expected["projs"].to_array();
            MNE_COMPARE(projs.size(), existing + expectedProjs.size());
            for (std::size_t p = 0; p < expectedProjs.size(); ++p) {
                const Projection& proj = projs[existing + p];
                MNE_COMPARE(proj.desc, expectedProjs[p]["desc"].to_std_string());
                MNE_COMPARE(proj.data.col_names, strings_of(expectedProjs[p]["col_names"]));
                const VectorXd vector = proj.data.data.row(0).transpose();
                const VectorXd reference = vector_of(expectedProjs[p]["data"]);
                // Equal up to the sign; the peak on the same channel
                const double sign = vector.dot(reference) < 0.0 ? -1.0 : 1.0;
                const double error = (sign * vector - reference).cwiseAbs().maxCoeff() / reference.cwiseAbs().maxCoeff();
                MNE_VERIFY2(error < 1e-6, std::format("{}: {}", proj.desc, error));
                Index peak = 0;
                Index expectedPeak = 0;
                vector.cwiseAbs().maxCoeff(&peak);
                reference.cwiseAbs().maxCoeff(&expectedPeak);
                MNE_COMPARE(peak, expectedPeak);
            }
        }
    }

    void projectorsAndBads_matchMnePython()
    {
        // raw.add_proj and raw.del_proj with the ECG projectors
        const JSONValue& ssp = m_oracle["ssp"];
        const int first = static_cast<int>(ssp["first_samp"].to_integer());
        MatrixXd data;
        MatrixXd times;
        MNE_VERIFY(m_raw.read_raw_segment(data, times, first, first + static_cast<int>(ssp["n_times"].to_integer()) - 1));
        ArtifactProjectionParams params = ArtifactProjectionParams::ecg();
        params.nGrad = params.nMag = params.nEeg = 1;
        params.dGradReject = params.dMagReject = params.dEegReject = params.dEogReject = 0.0;
        std::vector<Projection> ecg = ArtifactDetector::computeProjEcg(data, m_info, m_sfreq, params);
        ecg.erase(ecg.begin(), ecg.begin() + static_cast<std::ptrdiff_t>(m_info.projs.size()));
        const JSONValue& steps = m_oracle["proj_ops"];
        const auto descs = [](const Info& info) {
            StringList names;
            for (const Projection& proj : info.projs) {
                names.push_back(proj.desc);
            }
            return names;
        };
        Info info = m_info;
        MNE_VERIFY(add_proj(info, ecg).has_value());
        MNE_COMPARE(descs(info), strings_of(steps["add"]));
        MNE_VERIFY(add_proj(info, ecg).has_value());
        MNE_COMPARE(descs(info), strings_of(steps["add_again"]));
        MNE_VERIFY(del_proj(info, 0).has_value());
        MNE_COMPARE(descs(info), strings_of(steps["del_0"]));
        MNE_VERIFY(add_proj(info, {ecg.front()}, true).has_value());
        MNE_COMPARE(descs(info), strings_of(steps["remove_existing"]));
        MNE_VERIFY(!del_proj(info, 5).has_value());
        MNE_VERIFY(del_proj(info).has_value());
        MNE_COMPARE(descs(info), strings_of(steps["del_all"]));
        info.projs = {ecg.front()};
        info.projs.front().active = true;
        MNE_VERIFY(!del_proj(info).has_value());
        MNE_VERIFY(!add_proj(info, ecg, true).has_value());

        // raw.load_bad_channels(bad_file) and with force=True
        info = m_info;
        MNE_VERIFY(load_bad_channels(info, std::filesystem::path(DATA_DIR) / "bads.txt").has_value());
        MNE_COMPARE(info.bads, strings_of(m_oracle["load_bad_channels"]["bads"]));
        info = m_info;
        MNE_VERIFY(!load_bad_channels(info, std::filesystem::path(DATA_DIR) / "bads_force.txt").has_value());
        MNE_COMPARE(info.bads, m_info.bads);
        MNE_VERIFY(load_bad_channels(info, std::filesystem::path(DATA_DIR) / "bads_force.txt", true).has_value());
        MNE_COMPARE(info.bads, strings_of(m_oracle["load_bad_channels"]["forced"]));
        MNE_VERIFY(!load_bad_channels(info, std::filesystem::path(DATA_DIR) / "missing.txt").has_value());

        // raw.set_annotations: kept, clipped to the recording, dropped after it; MNE-Python keeps the times of
        // annotations in microseconds of the measurement date
        Annotations given;
        const double kept = m_oracle["set_annotations"]["onset"][1].to_double();
        given.append(m_oracle["set_annotations"]["onset"][0].to_double(), 1.0, "inside");
        given.append(kept, 5.0, "over_end");
        given.append(45.0, 1.0, "after");
        Expected<Annotations> set = set_annotations(given, m_info, m_data.cols());
        MNE_VERIFY(set.has_value() && same_annotations(*set, m_oracle["set_annotations"], 1e-6));
        Annotations foreign;
        foreign.append(1.0, 1.0, "BAD_x", {"EEG 999"});
        MNE_VERIFY(!set_annotations(foreign, m_info, m_data.cols()).has_value());
    }

    void createEpochsAndHeadPos_matchMnePython()
    {
        // create_ecg_epochs and create_eog_epochs on 60 s: the events and the epochs of the picks
        const JSONValue& ssp = m_oracle["ssp"];
        const int first = static_cast<int>(ssp["first_samp"].to_integer());
        MatrixXd data;
        MatrixXd times;
        MNE_VERIFY(m_raw.read_raw_segment(data, times, first, first + static_cast<int>(ssp["n_times"].to_integer()) - 1));
        for (const bool ecg : {true, false}) {
            const JSONValue& expected = m_oracle["create_epochs"][ecg ? "ecg" : "eog"];
            const std::vector<EpochData> epochs = ecg ? create_ecg_epochs(data, m_info, m_sfreq) : create_eog_epochs(data, m_info, m_sfreq);
            std::vector<int> events;
            for (const EpochData& epoch : epochs) {
                events.push_back(epoch.eventSample);
            }
            MNE_COMPARE(events, ints_of(expected["events"]));
            const Index samples = static_cast<Index>(expected["n_times"].to_integer());
            MatrixXd joined(m_picks.size(), samples * static_cast<Index>(epochs.size()));
            for (std::size_t e = 0; e < epochs.size(); ++e) {
                MNE_COMPARE(epochs[e].data.cols(), samples);
                joined.middleCols(static_cast<Index>(e) * samples, samples) = rows(epochs[e].data, m_picks);
            }
            const double error = deviation(joined, expected["data"], m_stride);
            MNE_VERIFY2(error < 1e-12, std::format("create_{}_epochs: {}", ecg ? "ecg" : "eog", error));
        }

        // mne.chpi.read_head_pos, write_head_pos and head_pos_to_trans_rot_t
        const JSONValue& expected = m_oracle["head_pos"];
        Expected<std::vector<HeadPosition>> positions = MovementCompensation::read_head_pos(std::filesystem::path(DATA_DIR) / "head_pos.pos");
        MNE_VERIFY(positions.has_value());
        MNE_COMPARE(positions->size(), expected["read"].to_array().size());
        for (std::size_t k = 0; k < positions->size(); ++k) {
            const VectorXd row = vector_of(expected["read"][k]);
            const HeadPosition& position = (*positions)[k];
            VectorXd got(10);
            got << position.dTime, position.rotation.x(), position.rotation.y(), position.rotation.z(), position.translation, position.dGof, position.dError,
                position.dVelocity;
            MNE_VERIFY((got - row).cwiseAbs().maxCoeff() < 1e-12);
        }
        const TemporaryDirectory dir;
        MNE_VERIFY(MovementCompensation::write_head_pos(dir.file_path("written.pos"), *positions).has_value());
        MNE_COMPARE(read_text_file(dir.file_path("written.pos")).value(), read_text_file(std::filesystem::path(DATA_DIR) / "head_pos.pos").value());
        const HeadPositionTransforms transforms = head_pos_to_trans_rot_t(*positions);
        for (std::size_t k = 0; k < positions->size(); ++k) {
            MNE_VERIFY((transforms.translation[k] - vector_of(expected["trans"][k])).cwiseAbs().maxCoeff() < 1e-15);
            const VectorXd rotation = vector_of(expected["rot"][k]);
            const Eigen::Matrix<double, 3, 3, Eigen::RowMajor> rowMajor = transforms.rotation[k];
            MNE_VERIFY((Eigen::Map<const VectorXd>(rowMajor.data(), 9) - rotation).cwiseAbs().maxCoeff() < 1e-12);
            MNE_VERIFY(std::abs(transforms.time[k] - expected["t"][k].to_double()) < 1e-12);
        }
    }

    void findBadChannelsLof_matchesMnePython()
    {
        // find_bad_channels_lof(raw, picks=..., return_scores=True): the bad channels and every score
        for (const auto& [key, value] : m_oracle["lof"].to_object()) {
            BadChannelsLOFParams params;
            params.picks = {value["picks"].to_std_string()};
            params.iNNeighbors = static_cast<int>(value["n_neighbors"].to_integer());
            params.dThreshold = value["threshold"].to_double();
            VectorXd scores;
            Expected<StringList> bads = find_bad_channels_lof(m_data, m_info, params, &scores);
            MNE_VERIFY2(bads.has_value(), key.c_str());
            MNE_COMPARE(*bads, strings_of(value["bads"]));
            const VectorXd expected = vector_of(value["scores"]);
            MNE_COMPARE(scores.size(), expected.size());
            MNE_VERIFY2((scores - expected).cwiseAbs().maxCoeff() < 1e-9 * expected.cwiseAbs().maxCoeff(),
                        std::format("{}: LOF scores deviate by {:g}", key, (scores - expected).cwiseAbs().maxCoeff()).c_str());
        }
        BadChannelsLOFParams mixed;
        mixed.picks = {"eeg", "eog"};
        MNE_VERIFY(!find_bad_channels_lof(m_data, m_info, mixed).has_value());
        MNE_VERIFY(!find_bad_channels_lof(m_data, m_info).has_value()); // the data channels are of three types
        BadChannelsLOFParams single;
        single.picks = {"EOG 061"};
        MNE_VERIFY(!find_bad_channels_lof(m_data, m_info, single).has_value());
        MNE_VERIFY(!find_bad_channels_lof(m_data.topRows(3), m_info, single).has_value());
        BadChannelsLOFParams unknown;
        unknown.picks = {"EEG 999"};
        MNE_VERIFY(!find_bad_channels_lof(m_data, m_info, unknown).has_value());
    }

    void fixStimArtifact_matchesMnePython()
    {
        // fix_stim_artifact(raw.pick(PICKS), events, event_id=1, tmin=-0.005, tmax=0.02, mode=...)
        const JSONValue& expected = m_oracle["fix_stim_artifact"];
        const JSONArray& rowsOfEvents = expected["events"].to_array();
        Matrix<int> events(rowsOfEvents.size(), 3);
        for (std::size_t e = 0; e < rowsOfEvents.size(); ++e) {
            for (std::size_t j = 0; j < 3; ++j) {
                events[e, j] = static_cast<int>(rowsOfEvents[e][j].to_double());
            }
        }
        const std::pair<double, double> baseline{expected["baseline"][0].to_double(), expected["baseline"][1].to_double()};
        const struct
        {
            const char* key;
            StimArtifactMode mode;
        } modes[] = {{"linear", StimArtifactMode::Linear}, {"window", StimArtifactMode::Window}, {"constant", StimArtifactMode::Constant}};
        for (const auto& [key, mode] : modes) {
            // The data channels of PICKS, MNE-Python's default picks: EOG 061 is left as it is
            MatrixXd data = rows(m_data, m_picks);
            const MatrixView<double> samples(data.data(), data.rows(), data.cols());
            constexpr std::array dataRows{0, 1, 2, 3};
            MNE_VERIFY(fix_stim_artifact(samples, events, m_sfreq, static_cast<int>(expected["event_id"].to_integer()), expected["tmin"].to_double(),
                                         expected["tmax"].to_double(), mode, baseline, m_first, dataRows)
                           .has_value());
            const double worst = deviation(data, expected[key], m_stride);
            MNE_VERIFY2(worst < 1e-12, std::format("{}: deviation {:g}", key, worst).c_str());
        }
    }

    void annotateMuscleZscore_matchesMnePython()
    {
        // annotate_muscle_zscore(raw, ch_type=None | "grad" | "eeg", threshold=3, min_length_good=0.2)
        for (const auto& [key, value] : m_oracle["muscle"].to_object()) {
            AnnotateMuscleZscoreParams params;
            params.sChType = value["ch_type"].to_std_string();
            params.dThreshold = 3.0;
            params.dMinLengthGood = 0.2;
            Eigen::RowVectorXd scores;
            const Annotations found = annotate_muscle_zscore(m_data, m_info, m_sfreq, params, &scores);
            MNE_VERIFY2(same_annotations(found, value["annotations"], 0.5 / m_sfreq), key.c_str());
            const VectorXd expected = vector_of(value["scores"]);
            MNE_COMPARE(scores.size(), static_cast<Index>(value["n_scores"].to_integer()));
            double worst = 0.0;
            for (Index i = 0; i < expected.size(); ++i) {
                worst = std::max(worst, std::abs(scores(i * m_stride) - expected(i)));
            }
            MNE_VERIFY2(worst < 1e-8, std::format("{}: scores deviate by {:g}", key, worst).c_str());
        }
    }

    void movement_matchesMnePython()
    {
        // compute_average_dev_head_t(raw, pos) and annotate_movement(raw, pos, 20 deg/s, 4 cm/s, 2 cm)
        const JSONValue& expected = m_oracle["movement"];
        std::vector<HeadPosition> positions;
        for (const JSONValue& row : expected["pos"].to_array()) {
            const VectorXd v = vector_of(row);
            HeadPosition position;
            position.dTime = v(0);
            position.rotation = Eigen::Quaterniond(std::sqrt(std::max(0.0, 1.0 - v.segment<3>(1).squaredNorm())), v(1), v(2), v(3));
            position.translation = v.segment<3>(4);
            positions.push_back(position);
        }
        const auto matrix_of = [](const JSONValue& values) {
            const VectorXd v = vector_of(values);
            return Eigen::Matrix<double, 4, 4, Eigen::RowMajor>(Eigen::Map<const Eigen::Matrix<double, 4, 4, Eigen::RowMajor>>(v.data()));
        };
        const Index nTimes = m_data.cols();
        Expected<Eigen::Matrix4d> average = compute_average_dev_head_t(positions, m_sfreq, m_first, nTimes);
        MNE_VERIFY(average.has_value());
        MNE_VERIFY((*average - Eigen::Matrix4d(matrix_of(expected["average"]))).cwiseAbs().maxCoeff() < 1e-12);
        Annotations bad;
        bad.append(expected["bad_annotation"]["onset"].to_double(), expected["bad_annotation"]["duration"].to_double(), "BAD_move");
        bad.append(1.0, 2.0, "keep");
        average = compute_average_dev_head_t(positions, m_sfreq, m_first, nTimes, &bad);
        MNE_VERIFY(average.has_value());
        MNE_VERIFY((*average - Eigen::Matrix4d(matrix_of(expected["average_bad"]))).cwiseAbs().maxCoeff() < 1e-12);

        MatrixX3d coils(static_cast<Index>(expected["coils"].to_array().size()), 3);
        for (Index c = 0; c < coils.rows(); ++c) {
            coils.row(c) = vector_of(expected["coils"][static_cast<std::size_t>(c)]).transpose();
        }
        AnnotateMovementParams params;
        params.rotation_velocity_limit = 20.0;
        params.translation_velocity_limit = 0.04;
        params.mean_distance_limit = 0.02;
        for (const bool useAverage : {true, false}) {
            params.use_average_dev_head_t = useAverage;
            const JSONValue& result = expected[useAverage ? "annotate_average" : "annotate_info"];
            MatrixXd displacement;
            Expected<Annotations> found = annotate_movement(positions, m_sfreq, m_first, nTimes, Eigen::Matrix4d(matrix_of(expected["dev_head_t"])), coils, params,
                                                            nullptr, &displacement);
            MNE_VERIFY(found.has_value());
            MNE_VERIFY2(same_annotations(*found, result["annotations"], 1e-9), useAverage ? "average" : "info");
            const JSONArray& rowsOfDisplacement = result["displacement"].to_array();
            MNE_COMPARE(displacement.rows(), static_cast<Index>(rowsOfDisplacement.size()));
            for (std::size_t k = 0; k < rowsOfDisplacement.size(); ++k) {
                MNE_VERIFY((displacement.row(static_cast<Index>(k)).transpose() - vector_of(rowsOfDisplacement[k])).cwiseAbs().maxCoeff() < 1e-12);
            }
        }

        // Errors: too few positions, positions out of order, no coils, no good sample
        const std::vector<HeadPosition> one(positions.begin(), positions.begin() + 1);
        MNE_VERIFY(!annotate_movement(one, m_sfreq, m_first, nTimes, Eigen::Matrix4d::Identity(), coils, params).has_value());
        MNE_VERIFY(!annotate_movement(positions, m_sfreq, m_first, nTimes, Eigen::Matrix4d::Identity(), MatrixX3d(), params).has_value());
        std::vector<HeadPosition> reversed(positions.rbegin(), positions.rend());
        MNE_VERIFY(!compute_average_dev_head_t(reversed, m_sfreq, m_first, nTimes).has_value());
        params.use_average_dev_head_t = true;
        MNE_VERIFY(!annotate_movement(reversed, m_sfreq, m_first, nTimes, Eigen::Matrix4d::Identity(), coils, params).has_value());
        MNE_VERIFY(!compute_average_dev_head_t({}, m_sfreq, m_first, nTimes).has_value());
        std::vector<HeadPosition> late = positions;
        for (HeadPosition& position : late) {
            position.dTime += 100.0;
        }
        MNE_VERIFY(!compute_average_dev_head_t(late, m_sfreq, m_first, nTimes).has_value());
        Annotations all;
        all.append(0.0, 40.0, "bad_all");
        MNE_VERIFY(!compute_average_dev_head_t(positions, m_sfreq, m_first, nTimes, &all).has_value());
        std::vector<HeadPosition> far = positions;
        for (HeadPosition& position : far) {
            position.translation = Eigen::Vector3d(2.0, 0.0, 0.0);
        }
        {
            ScopedLogCapture capture;
            MNE_VERIFY(compute_average_dev_head_t(far, m_sfreq, m_first, nTimes).has_value());
            MNE_VERIFY(capture.contains(mne::Log::Level::Warning, "implausible head position"));
        }
        AnnotateMovementParams none;
        Expected<Annotations> nothing = annotate_movement(positions, m_sfreq, m_first, nTimes, Eigen::Matrix4d::Identity(), MatrixX3d(), none);
        MNE_VERIFY(nothing.has_value() && nothing->size() == 0);
    }

    void interpolateBads_matchesMnePython()
    {
        // raw.pick("eeg").interpolate_bads(): the spherical spline about the head-shape origin
        const JSONValue& expected = m_oracle["interpolate_bads"];
        const VectorXd origin = vector_of(expected["origin"]);
        for (const char* key : {"one", "two"}) {
            Info info = m_info;
            MatrixXd data = m_data;
            MNE_VERIFY(pick_raw(info, data, *m_info.pick({"eeg"})).has_value());
            info.bads = strings_of(expected[key]["bads"]);
            // The interpolation matrix of MNE-Python
            std::vector<int> goods;
            std::vector<int> bads;
            for (int k = 0; k < info.nchan; ++k) {
                (info.isBad(info.ch_names[static_cast<std::size_t>(k)]) ? bads : goods).push_back(k);
            }
            const auto positions = [&info, &origin](const std::vector<int>& picks) {
                MatrixX3d rows(static_cast<Index>(picks.size()), 3);
                for (std::size_t k = 0; k < picks.size(); ++k) {
                    rows.row(static_cast<Index>(k)) = info.chs[static_cast<std::size_t>(picks[k])].chpos.r0.cast<double>().transpose() - origin.transpose();
                }
                return rows;
            };
            const MatrixXd matrix = make_interpolation_matrix(positions(goods), positions(bads));
            const JSONArray& expectedRows = expected[key]["matrix"].to_array();
            MNE_COMPARE(matrix.rows(), static_cast<Index>(expectedRows.size()));
            for (Index r = 0; r < matrix.rows(); ++r) {
                const VectorXd reference = vector_of(expectedRows[static_cast<std::size_t>(r)]);
                const double error = (matrix.row(r).transpose() - reference).cwiseAbs().maxCoeff() / reference.cwiseAbs().maxCoeff();
                MNE_VERIFY2(error < 1e-9, std::format("{}: interpolation matrix {}", key, error));
            }
            // interpolate_bads(reset_bads=True)
            Expected<std::vector<std::string>> interpolated = interpolate_bads(info, data);
            MNE_VERIFY(interpolated.has_value());
            std::vector<std::string> sortedBads = strings_of(expected[key]["bads"]);
            std::ranges::sort(sortedBads);
            std::vector<std::string> sortedInterpolated = *interpolated;
            std::ranges::sort(sortedInterpolated);
            MNE_COMPARE(sortedInterpolated, sortedBads);
            MNE_COMPARE(info.bads, strings_of(expected[key]["bads_left"]));
            const double error = deviation(rows(data, info_pick(info, strings_of(expected[key]["bads"]))), expected[key]["data"], m_stride);
            MNE_VERIFY2(error < 1e-9, std::format("{}: interpolated data {}", key, error));
        }
        // D45: EEG 053 is interpolated from its neighbours: its three largest weights are on three of its six nearest
        // good electrodes
        Info info = m_info;
        MatrixXd data = m_data;
        MNE_VERIFY(pick_raw(info, data, *m_info.pick({"eeg"})).has_value());
        std::vector<int> goods;
        for (int k = 0; k < info.nchan; ++k) {
            if (!info.isBad(info.ch_names[static_cast<std::size_t>(k)])) {
                goods.push_back(k);
            }
        }
        const Eigen::Vector3d bad = info.chs[static_cast<std::size_t>(info.channelIndex("EEG 053"))].chpos.r0.cast<double>();
        MatrixX3d goodPositions(static_cast<Index>(goods.size()), 3);
        std::vector<std::pair<double, int>> byDistance;
        for (std::size_t k = 0; k < goods.size(); ++k) {
            goodPositions.row(static_cast<Index>(k)) = info.chs[static_cast<std::size_t>(goods[k])].chpos.r0.cast<double>().transpose() - origin.transpose();
            byDistance.emplace_back((info.chs[static_cast<std::size_t>(goods[k])].chpos.r0.cast<double>() - bad).norm(), static_cast<int>(k));
        }
        std::ranges::sort(byDistance);
        MatrixX3d badPosition(1, 3);
        badPosition.row(0) = (bad - origin).transpose();
        const VectorXd weights = make_interpolation_matrix(goodPositions, badPosition).row(0).transpose();
        std::vector<std::pair<double, int>> byWeight;
        for (Index k = 0; k < weights.size(); ++k) {
            byWeight.emplace_back(-weights(k), static_cast<int>(k));
        }
        std::ranges::sort(byWeight);
        for (int k = 0; k < 3; ++k) {
            const bool near = std::ranges::any_of(byDistance.begin(), byDistance.begin() + 6, [&](const std::pair<double, int>& d) { return d.second == byWeight[static_cast<std::size_t>(k)].second; });
            MNE_VERIFY2(near, std::format("weight {} on {}", -byWeight[static_cast<std::size_t>(k)].first, info.ch_names[static_cast<std::size_t>(goods[static_cast<std::size_t>(byWeight[static_cast<std::size_t>(k)].second)])]));
        }
        // Nothing to do without bad EEG channels, an explicit origin, and the errors
        Info clean = info;
        clean.bads.clear();
        MatrixXd cleanData = data;
        Expected<std::vector<std::string>> none = interpolate_bads(clean, cleanData);
        MNE_VERIFY(none.has_value() && none->empty() && cleanData == data);
        Info explicitOrigin = info;
        MatrixXd explicitData = data;
        MNE_VERIFY(interpolate_bads(explicitOrigin, explicitData, false, Eigen::Vector3d(origin)).has_value());
        MNE_COMPARE(explicitOrigin.bads, info.bads);
        MatrixXd wrong = data.topRows(3);
        MNE_VERIFY(!interpolate_bads(info, wrong).has_value());
        Info allBad = info;
        allBad.bads = info.ch_names;
        MNE_VERIFY(!interpolate_bads(allBad, data).has_value());
        Info noDig = info;
        noDig.dig.clear();
        MNE_VERIFY(!interpolate_bads(noDig, data).has_value());
    }

private:
    static RowVectorXi info_pick(const Info& info, const StringList& names)
    {
        Expected<RowVectorXi> sel = info.pick(names);
        return sel ? *sel : RowVectorXi();
    }

    static MatrixXd rows(const MatrixXd& data, const RowVectorXi& sel)
    {
        MatrixXd picked(sel.size(), data.cols());
        for (Index k = 0; k < sel.size(); ++k) {
            picked.row(k) = data.row(sel(k));
        }
        return picked;
    }

    JSONDocument m_oracle;
    Raw m_raw;
    Info m_info;
    MatrixXd m_data;
    RowVectorXi m_picks;
    int m_first = 0;
    int m_stride = 1;
    double m_sfreq = 0.0;
};

MNE_TEST_MAIN(TestDspPreprocessingPython,
              MNE_TEST(getChannelTypes_matchesMnePython),
              MNE_TEST(pick_matchesMnePython),
              MNE_TEST(crop_matchesMnePython),
              MNE_TEST(renameAndSetChannelTypes_matchMnePython),
              MNE_TEST(dropReorderRescaleAdd_matchMnePython),
              MNE_TEST(appendAndMeasDate_matchMnePython),
              MNE_TEST(annotations_matchMnePython),
              MNE_TEST(computeProjEcgEog_matchesMnePython),
              MNE_TEST(projectorsAndBads_matchMnePython),
              MNE_TEST(createEpochsAndHeadPos_matchMnePython),
              MNE_TEST(findBadChannelsLof_matchesMnePython),
              MNE_TEST(fixStimArtifact_matchesMnePython),
              MNE_TEST(annotateMuscleZscore_matchesMnePython),
              MNE_TEST(movement_matchesMnePython),
              MNE_TEST(interpolateBads_matchesMnePython))
