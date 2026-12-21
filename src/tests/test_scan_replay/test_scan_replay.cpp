//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan_replay.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    T23.4: MNE Scan replays the sample recording through its file replay device into the averages of the left
 *           auditory tones and their dSPM with the MEG inverse operator of the sample data (scan_sample_inverse.mna),
 *           and the peaks of the JSON summaries of observe.result equal MNE-Python's; the example "Auditory Source
 *           Estimate" (scan_dspm.mna) localizes its average 0.1 s after the tone on the superior temporal gyrus.
 *
 * The expected values were generated with MNE-Python (data/make_replay_oracle.py, data/replay_oracle.json):
 * mne.Epochs(raw, events, 1, -0.2, 0.5, baseline=(None, 0), reject=dict(grad=4000e-13, mag=4e-12, eog=150e-6),
 * proj=True).average() of the whole sample_audvis_raw.fif, evoked.get_peak per channel type, and
 * mne.minimum_norm.apply_inverse(evoked, read_inverse_operator(sample_audvis-meg-oct-6-meg-inv.fif), 1/9, "dSPM")
 * with its peak: vertex, aparc label and position in MRI surface RAS; at the time the setup publishes (0.1016 s after
 * the tone, stc.times of the epoch from -0.2 s) the values, the time course of the largest source and the largest
 * value of every time.
 *
 * The example "Auditory Source Estimate" band-passes the replay, follows its running noise covariance and publishes
 * the dSPM of the left auditory average 0.1 s after the tone. Its estimate is compared with the batch dSPM of
 * mne::InverseOperator and mne::MinimumNorm, made from the average and the covariance the service publishes (the
 * operator MNE-Python's make_inverse_operator() makes, see inverse_made of the oracle: within 7.6e-5); MNE-Python's
 * apply_inverse() of the same average and covariance peaks at lh vertex 70819, superiortemporal-lh, at 99.9 ms.
 *
 * An EEG estimate of the sample inverse setup (channel_types eeg, the MEG and EEG forward solution) is refused without
 * the EEG average reference projector, as MNE-Python's apply_inverse() refuses it; with the projector that
 * noise_reduction_stream's eeg_reference adds it equals MNE-Python's dSPM of the averages with
 * raw.set_eeg_reference(projection=True) (eeg of the oracle): the averages agree to 1.2e-14, the EEG operator made from
 * the same forward solution and covariance differs from make_inverse_operator()'s by up to 9.8e-5 of the largest value
 * (median 2.3e-5, 6e-6 at the peak), so the values are compared within 2e-4 and the peak within 1e-4.
 *
 * In the volume source space of sample_audvis-meg-vol-7-fwd.fif the sample inverse setup is refused with loose 0.2, as
 * MNE-Python's make_inverse_operator() refuses it (a volume has no cortical normal); with loose 1 its dSPM equals
 * MNE-Python's (volume of the oracle): the largest source, its grid vertex and MRI position and the values.
 *
 * Tolerance and why. The replay reads the same samples, applies the same SSP projectors and averages the same epochs,
 * so the number of epochs, the peak channels, samples and times are equal and the evoked values agree to the
 * rounding of the oracle (relative 1e-6). The dSPM operator is built from the forward solution and the noise
 * covariance of the sample inverse operator in double precision and agrees with MNE-Python's operator of that file to
 * relative 1e-4 (the oracle's operator made with make_inverse_operator differs from the file's by 7.6e-5 of the
 * largest value); the peak vertex, label and position are equal.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "scan_result_summary.h"
#include "scan_session.h"
#include <mne/base/byte_stream.h>
#include <mne/base/cbor.h>
#include <mne/base/json.h>
#include <mne/base/log.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/channel_info.h>
#include <mne/core/channel_name.h>
#include <mne/core/constants.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/raw.h>
#include <mne/fwd/forward.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/inv/inverse_operator.h>
#include <mne/inv/minimum_norm/minimum_norm.h>
#include <mne/inv/source_estimate.h>
#include <mne/io/fiff/fiff_raw_io.h>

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
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <thread>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr double kEvokedTolerance = 1e-6;
constexpr double kEstimateTolerance = 1e-4;
constexpr double kEegValuesTolerance = 2e-4;
constexpr double kPositionToleranceMm = 0.01;

/** @return The resources next to the tests: MNE Scan's setups and the data. */
std::filesystem::path resources()
{
    return mne::executable_dir() / ".." / "resources";
}

/** @return The MNE-sample-data folder of the resources. */
std::filesystem::path sample_data()
{
    return resources() / "data" / "MNE-sample-data";
}

/** @return The oracle of MNE-Python. */
JSONObject oracle()
{
    const Expected<std::string> text = read_text_file(std::filesystem::path(DATA_DIR) / "replay_oracle.json");
    const JSONDocument document = JSONDocument::from_json(text ? *text : std::string());
    return document.is_object() ? document.object() : JSONObject();
}

/** @return Whether @p got lies within @p relative of @p expected. */
bool near(double got, double expected, double relative)
{
    return std::abs(got - expected) <= relative * std::abs(expected);
}

/** @return The binary (CBOR) form of a published result; null if there is none. */
CBORValue binary_result(const ScanSession& session, std::string_view node, std::string_view name)
{
    const auto result = session.result(node, name, "cbor");
    if (!result) {
        return {};
    }
    const std::optional<std::vector<std::byte>> bytes = from_base64((*result)["data"].to_string());
    return bytes ? CBORValue::from_cbor(*bytes) : CBORValue();
}

/** @return A matrix of little-endian doubles, column-major, of a CBOR byte string; empty if the sizes differ. */
Eigen::MatrixXd matrix_of(const CBORValue& member, std::int64_t rows, std::int64_t cols)
{
    const CborByteArray& bytes = member.to_byte_array();
    Eigen::MatrixXd matrix(rows, cols);
    if (bytes.size() != static_cast<std::size_t>(matrix.size()) * sizeof(double)) {
        return {};
    }
    if (!bytes.empty()) {
        std::memcpy(matrix.data(), bytes.data(), bytes.size());
    }
    return matrix;
}

/** @return The strings of a CBOR array. */
StringList strings_of(const CBORValue& value)
{
    StringList list;
    const CBORArray& array = value.to_array();
    list.reserve(array.size());
    for (std::size_t i = 0; i < array.size(); ++i) {
        list.emplace_back(array.at(i).to_string());
    }
    return list;
}

/** @return The numbers of a JSON array. */
Eigen::VectorXd numbers(const JSONValue& array)
{
    const JSONArray& list = array.to_array();
    Eigen::VectorXd values(static_cast<Eigen::Index>(list.size()));
    for (std::size_t i = 0; i < list.size(); ++i) {
        values(static_cast<Eigen::Index>(i)) = list[i].to_double();
    }
    return values;
}

/** @return The largest difference of @p got from @p expected, relative to the largest magnitude of @p expected. */
double relative_error(const Eigen::VectorXd& got, const Eigen::VectorXd& expected)
{
    if (got.size() != expected.size() || expected.size() == 0) {
        return 1.0;
    }
    return (got - expected).cwiseAbs().maxCoeff() / expected.cwiseAbs().maxCoeff();
}

/** @return @p text with the first @p from replaced by @p to; unchanged if it has none. */
std::string replaced(std::string text, std::string_view from, std::string_view to)
{
    if (const std::size_t at = text.find(from); at != std::string::npos) {
        text.replace(at, from.size(), to);
    }
    return text;
}

/** @return Why a session refuses to load or run @p setup; empty if it runs. */
std::string refusal_of(const std::filesystem::path& setup, const std::filesystem::path& output)
{
    ScanSession session(ScanSession::Options{.application = "test_scan_replay",
                                             .version = "3.0.0",
                                             .output_dir = output,
                                             .presets_file = {},
                                             .shared_displays = false,
                                             .timing = false,
                                             .agents_act = true});
    if (const auto loaded = session.load(setup); !loaded) {
        return loaded.error().message;
    }
    if (const auto started = session.start(); !started) {
        return started.error().message;
    }
    const auto deadline = mne::test::deadline();
    while (session.run_error().empty() && !session.finished() && std::chrono::steady_clock::now() < deadline) {
        session.poll();
        std::this_thread::sleep_for(50ms);
    }
    return session.run_error();
}

/**
 * Runs a loaded session to the end of its replay, at most until the deadline of the test's time limit.
 *
 * @return Why it did not end; empty if it did.
 */
std::string run_to_end(ScanSession& session)
{
    if (const auto started = session.start(); !started) {
        return started.error().message;
    }
    const auto deadline = mne::test::deadline();
    while (!session.finished() && std::chrono::steady_clock::now() < deadline) {
        session.poll();
        std::this_thread::sleep_for(50ms);
    }
    if (!session.finished()) {
        return std::format("the replay has not ended ({}) {} s after the test started, nine tenths of its TIMEOUT", session.state(),
                           std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - mne::test::started()).count());
    }
    return session.run_error();
}

/** @return A channel of a kind and unit. */
ChannelInfo channel(const std::string& name, int kind, int unit)
{
    ChannelInfo ch;
    ch.ch_name = name;
    ch.kind = kind;
    ch.unit = unit;
    return ch;
}

} // namespace

//=============================================================================================================
/**
 * @brief MNE Scan's replay of the sample recording against MNE-Python.
 */
class TestScanReplay
{
public:
    void initTestCase();
    void findsThePeaksOfEvokedResponses();
    void placesThePeakOfAnEstimate();
    void replaysTheSampleRecordingLikeMnePython();
    void localizesTheAuditoryExampleAfterTheTone();
    void localizesEegOnlyWithTheAverageReference();
    void localizesInTheVolumeWithFreeOrientations();

private:
    mne::TemporaryDirectory m_dir;
};

//=============================================================================================================

void TestScanReplay::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    static_cast<void>(mne::test::set_environment("MNE_CPP_SETTINGS_DIR", mne::utf8_from_path(m_dir.file_path("settings"))));
}

//=============================================================================================================

void TestScanReplay::findsThePeaksOfEvokedResponses()
{
    // A gradiometer, a bad gradiometer with the largest values, a magnetometer and a trigger channel: as get_peak, the
    // bad channel is left out, the value keeps its sign and a type without channels has no peak
    EvokedSet set;
    set.info.chs = {channel("MEG 0113", FIFFV_MEG_CH, FIFF_UNIT_T_M), channel("MEG 2443", FIFFV_MEG_CH, FIFF_UNIT_T_M), channel("MEG 0111", FIFFV_MEG_CH, FIFF_UNIT_T),
                    channel("STI 014", FIFFV_STIM_CH, FIFF_UNIT_V)};
    set.info.bads = {"MEG 2443"};
    Evoked response;
    response.comment = "1";
    response.nave = 12;
    response.times = Eigen::RowVectorXf::LinSpaced(4, -0.1f, 0.2f);
    response.data = Eigen::MatrixXd{{1e-12, -3e-12, 2e-12, 0.0}, {9e-11, 9e-11, 9e-11, 9e-11}, {1e-14, 2e-14, -5e-14, 4e-14}, {0.0, 1.0, 0.0, 0.0}};
    set.evoked.push_back(response);

    const JSONArray responses = evoked_peaks_json(set);
    MNE_COMPARE(responses.size(), std::size_t{1});
    const JSONObject first = responses.first().to_object();
    MNE_COMPARE(first["comment"].to_std_string(), std::string("1"));
    MNE_COMPARE(first["nave"].to_integer(), std::int64_t{12});
    MNE_COMPARE(first["samples"].to_integer(), std::int64_t{4});
    MNE_VERIFY(near(first["tmin"].to_double(), -0.1, 1e-6) && near(first["tmax"].to_double(), 0.2, 1e-6));
    const JSONObject& peaks = first["peaks"].to_object();
    MNE_COMPARE(peaks["grad"]["channel"].to_std_string(), std::string("MEG 0113"));
    MNE_COMPARE(peaks["grad"]["sample"].to_integer(), std::int64_t{1});
    MNE_COMPARE(peaks["grad"]["value"].to_double(), -3e-12);
    MNE_VERIFY(near(peaks["grad"]["time"].to_double(), 0.0, 1e-6) || std::abs(peaks["grad"]["time"].to_double()) < 1e-7);
    MNE_COMPARE(peaks["mag"]["channel"].to_std_string(), std::string("MEG 0111"));
    MNE_COMPARE(peaks["mag"]["value"].to_double(), -5e-14);
    MNE_VERIFY(!peaks.contains("eeg"));
}

//=============================================================================================================

void TestScanReplay::placesThePeakOfAnEstimate()
{
    const auto spaces = SourceSpaces::read(sample_data() / "MEG" / "sample" / "sample_audvis-meg-oct-6-fwd.fif", false);
    MNE_VERIFY2(spaces, spaces ? "" : spaces.error().what());
    MNE_COMPARE(spaces->size(), 2);
    const auto left = static_cast<Eigen::Index>((*spaces)[0].vertno.size());
    const auto sources = left + static_cast<Eigen::Index>((*spaces)[1].vertno.size());

    // An estimate that does not fit the source spaces has no peak
    MNE_VERIFY(estimate_peak_json(Eigen::VectorXd::Ones(sources - 1), *spaces, {}).empty());
    MNE_VERIFY(estimate_peak_json(Eigen::VectorXd(), *spaces, {}).empty());

    // A negative peak on the right hemisphere: its vertex, position and, with the subjects, its aparc label
    Eigen::VectorXd values = Eigen::VectorXd::Constant(sources, 0.5);
    values(left + 10) = -4.0;
    const JSONObject peak = estimate_peak_json(values, *spaces, {});
    MNE_COMPARE(peak["source"].to_integer(), static_cast<std::int64_t>(left + 10));
    MNE_COMPARE(peak["hemisphere"].to_std_string(), std::string("rh"));
    const int vertex = (*spaces)[1].vertno[10].value();
    MNE_COMPARE(peak["vertex"].to_integer(), static_cast<std::int64_t>(vertex));
    MNE_COMPARE(peak["value"].to_double(), -4.0);
    MNE_COMPARE(peak["magnitude"].to_double(), 4.0);
    MNE_COMPARE(peak["frame"].to_std_string(), std::string("MRI (surface RAS)"));
    MNE_VERIFY(near(peak["position_mm"][std::size_t{0}].to_double(), (*spaces)[1].rr(vertex, 0) * 1000.0, 1e-6));
    MNE_VERIFY(!peak.contains("label"));
    // The forward solution does not name its subject: the subject whose annotation fits its surface (sample, not
    // fsaverage), and the label of the vertex there
    const JSONObject labelled = estimate_peak_json(values, *spaces, sample_data() / "subjects");
    MNE_COMPARE(labelled["subject"].to_std_string(), std::string("sample"));
    MNE_VERIFY2(labelled["label"].to_string().ends_with("-rh"), labelled["label"].to_std_string().c_str());
    MNE_VERIFY(!estimate_peak_json(values, *spaces, m_dir.path()).contains("label"));
    // A vertex aparc leaves unlabelled (source 1051 of the left hemisphere, vertex 50407: its annotation value is in no
    // entry of the colour table, as mne.label._read_annot reads it) has no label
    Eigen::VectorXd medial = Eigen::VectorXd::Zero(sources);
    medial(1051) = 2.0;
    const JSONObject unnamed = estimate_peak_json(medial, *spaces, sample_data() / "subjects");
    MNE_COMPARE(unnamed["vertex"].to_integer(), std::int64_t{50407});
    MNE_COMPARE(unnamed["subject"].to_std_string(), std::string("sample"));
    MNE_VERIFY(!unnamed.contains("label"));
    // A source space that names its subject is looked up by its name only
    SourceSpaces named = *spaces;
    named[1].subject = "fsaverage";
    MNE_VERIFY2(estimate_peak_json(values, named, sample_data() / "subjects")["subject"].to_string() == "fsaverage",
                estimate_peak_json(values, named, sample_data() / "subjects")["subject"].to_std_string().c_str());
    named[1].subject = "nobody";
    MNE_VERIFY(!estimate_peak_json(values, named, sample_data() / "subjects").contains("label"));
}

//=============================================================================================================

void TestScanReplay::replaysTheSampleRecordingLikeMnePython()
{
    const JSONObject expected = oracle();
    MNE_VERIFY(!expected.empty());
    ScanSession session(ScanSession::Options{.application = "test_scan_replay",
                                             .version = "3.0.0",
                                             .output_dir = m_dir.file_path("output"),
                                             .presets_file = {},
                                             .shared_displays = false,
                                             .timing = false,
                                             .agents_act = true});
    const auto loaded = session.load(resources() / "mne_scan" / "setups" / "scan_sample_inverse.mna");
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    const std::string ran = run_to_end(session);
    MNE_VERIFY2(ran.empty(), ran.c_str());

    // The averages of the left auditory tones
    const auto evoked = session.result("average", "evoked", "json");
    MNE_VERIFY2(evoked, evoked ? "" : evoked.error().message.c_str());
    const JSONObject& oracleEvoked = expected["evoked"].to_object();
    const JSONObject response = (*evoked)["summary"]["responses"][std::size_t{0}].to_object();
    MNE_COMPARE(response["comment"].to_std_string(), std::string("1"));
    MNE_COMPARE(response["nave"].to_integer(), oracleEvoked["nave"].to_integer());
    MNE_COMPARE(response["samples"].to_integer(), oracleEvoked["samples"].to_integer());
    for (const std::string type : {"grad", "mag", "eeg"}) {
        const JSONObject& got = response["peaks"][type].to_object();
        const JSONObject& want = oracleEvoked["peaks"][type].to_object();
        Log::info("{}: {} at {:.4f} s {:.6g} (MNE-Python {} at {:.4f} s {:.6g})", type, got["channel"].to_string(), got["time"].to_double(), got["value"].to_double(),
                  want["channel"].to_string(), want["time"].to_double(), want["value"].to_double());
        MNE_COMPARE(got["channel"].to_std_string(), want["channel"].to_std_string());
        MNE_COMPARE(got["sample"].to_integer(), want["sample"].to_integer());
        MNE_VERIFY2(std::abs(got["time"].to_double() - want["time"].to_double()) < 1e-6, type.c_str());
        MNE_VERIFY2(near(got["value"].to_double(), want["value"].to_double(), kEvokedTolerance), type.c_str());
    }

    // The dSPM of the average at the published time, after the tone as stc.times: where MNE-Python's estimate peaks
    const JSONObject& oracleEstimate = expected["dspm"]["inverse_file"].to_object();
    const JSONObject& want = oracleEstimate["at_column"].to_object();
    MNE_COMPARE(oracleEstimate["column"].to_integer(), oracleEstimate["peak_sample"].to_integer());
    JSONObject estimate;
    const auto settled = mne::test::deadline();
    do {
        const auto published = session.result("inverse", "evoked_estimate", "json");
        MNE_VERIFY2(published, published ? "" : published.error().message.c_str());
        estimate = (*published)["summary"].to_object();
        std::this_thread::sleep_for(100ms);
    } while (estimate["nave"].to_integer() != oracleEvoked["nave"].to_integer() && std::chrono::steady_clock::now() < settled);
    MNE_COMPARE(estimate["nave"].to_integer(), oracleEvoked["nave"].to_integer());
    Log::info("dSPM published at {:.4f} s (MNE-Python {:.4f} s)", estimate["time"].to_double(), oracleEstimate["column_time"].to_double());
    MNE_VERIFY2(std::abs(estimate["time"].to_double() - oracleEstimate["column_time"].to_double()) < 1e-6, std::format("published at {} s", estimate["time"].to_double()).c_str());
    const JSONObject& peak = estimate["peak"].to_object();
    Log::info("dSPM peak {} vertex {} ({}) {:.6g} at [{:.2f} {:.2f} {:.2f}] mm (MNE-Python vertex {} ({}) {:.6g})", peak["hemisphere"].to_string(), peak["vertex"].to_integer(),
              peak["label"].to_string(), peak["value"].to_double(), peak["position_mm"][std::size_t{0}].to_double(), peak["position_mm"][std::size_t{1}].to_double(), peak["position_mm"][std::size_t{2}].to_double(),
              want["vertex"].to_integer(), want["label"].to_string(), want["value"].to_double());
    MNE_COMPARE(peak["hemisphere"].to_std_string(), want["hemisphere"].to_std_string());
    MNE_COMPARE(peak["vertex"].to_integer(), want["vertex"].to_integer());
    MNE_COMPARE(peak["label"].to_std_string(), std::string("superiortemporal-lh"));
    MNE_COMPARE(peak["label"].to_std_string(), want["label"].to_std_string());
    MNE_COMPARE(peak["frame"].to_std_string(), std::string("MRI (surface RAS)"));
    for (std::size_t axis = 0; axis < 3; ++axis) {
        MNE_VERIFY(std::abs(peak["position_mm"][axis].to_double() - want["position_mm"][axis].to_double()) <= kPositionToleranceMm);
    }
    MNE_VERIFY2(near(peak["value"].to_double(), want["value"].to_double(), kEstimateTolerance), std::format("{} vs {}", peak["value"].to_double(), want["value"].to_double()).c_str());

    // The values at that time, the time course of the source peaking then and the largest value of every time
    const CBORValue binary = binary_result(session, "inverse", "evoked_estimate");
    const Eigen::MatrixXd values = matrix_of(binary["data"], binary["rows"].to_integer(), 1);
    MNE_COMPARE(values.rows(), oracleEstimate["nsource"].to_integer());
    const Eigen::VectorXd everyHundredth = Eigen::Map<const Eigen::VectorXd, 0, Eigen::InnerStride<100>>(values.data(), (values.rows() + 99) / 100);
    const double valuesError = relative_error(everyHundredth, numbers(oracleEstimate["values_at_column"]));
    const double courseError = relative_error(matrix_of(binary["course"], oracleEvoked["samples"].to_integer(), 1), numbers(oracleEstimate["course_at_column"]));
    const double largestError = relative_error(matrix_of(binary["largest"], oracleEvoked["samples"].to_integer(), 1), numbers(oracleEstimate["largest"]));
    Log::info("dSPM values {:.3g}, time course {:.3g}, largest values {:.3g} of MNE-Python's", valuesError, courseError, largestError);
    MNE_VERIFY2(valuesError < kEstimateTolerance && courseError < kEstimateTolerance && largestError < kEstimateTolerance, "the estimate's values and time courses");
    MNE_VERIFY(std::abs(binary["tmin"].to_double() - oracleEstimate["tmin"].to_double()) < 1e-6);
    MNE_COMPARE(binary["source"].to_integer(), want["source"].to_integer());

    // The labels come from the subjects of SUBJECTS_DIR when it is set: one without the sample subject names none
    MNE_VERIFY(mne::test::set_environment("SUBJECTS_DIR", mne::utf8_from_path(m_dir.path())));
    const auto elsewhere = session.result("inverse", "evoked_estimate", "json");
    MNE_VERIFY(mne::test::unset_environment("SUBJECTS_DIR"));
    MNE_VERIFY(elsewhere);
    MNE_COMPARE((*elsewhere)["summary"]["peak"]["vertex"].to_integer(), want["vertex"].to_integer());
    MNE_VERIFY(!(*elsewhere)["summary"]["peak"].to_object().contains("label"));
}

//=============================================================================================================

void TestScanReplay::localizesTheAuditoryExampleAfterTheTone()
{
    // The example as the window opens it, replayed as fast as it computes
    ScanSession session(ScanSession::Options{.application = "test_scan_replay",
                                             .version = "3.0.0",
                                             .output_dir = m_dir.file_path("dspm"),
                                             .presets_file = {},
                                             .shared_displays = false,
                                             .timing = false,
                                             .agents_act = true});
    const auto loaded = session.load(resources() / "mne_scan" / "setups" / "scan_dspm.mna", "", "fiff://MNE-sample-data/MEG/sample/sample_audvis_raw.fif?realtime=0");
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    const std::string ran = run_to_end(session);
    MNE_VERIFY2(ran.empty(), ran.c_str());

    // The average of the left auditory tones and the covariance the example ends with
    const CBORValue evokedSet = binary_result(session, "average", "evoked");
    const CBORValue covariance = binary_result(session, "covariance", "covariance");
    MNE_VERIFY(evokedSet.is_map() && covariance.is_map());
    auto raw = read_raw_fif(sample_data() / "MEG" / "sample" / "sample_audvis_raw.fif");
    MNE_VERIFY(raw.has_value());
    const StringList channels = strings_of(evokedSet["channels"]);
    Eigen::RowVectorXi picks(std::ssize(channels));
    for (Eigen::Index i = 0; i < picks.size(); ++i) {
        picks(i) = channel_index(raw->info.ch_names, channels[static_cast<std::size_t>(i)]);
    }
    Evoked evoked;
    const CBORArray& responses = evokedSet["evoked"].to_array();
    for (std::size_t i = 0; i < responses.size(); ++i) {
        const CBORValue& response = responses.at(i);
        if (response["comment"].to_string() == "1") {
            evoked.info = raw->info.pick_info(picks);
            evoked.nave = static_cast<std::int32_t>(response["nave"].to_integer());
            evoked.comment = "1";
            evoked.data = matrix_of(response["data"], response["rows"].to_integer(), response["cols"].to_integer());
            evoked.first = static_cast<std::int32_t>(std::lround(response["tmin"].to_double() * response["sfreq"].to_double()));
            evoked.last = evoked.first + static_cast<std::int32_t>(evoked.data.cols()) - 1;
            evoked.times = Eigen::RowVectorXf::LinSpaced(evoked.data.cols(), static_cast<float>(evoked.first), static_cast<float>(evoked.last)) / static_cast<float>(evoked.info.sfreq);
        }
    }
    MNE_VERIFY(evoked.data.cols() > 0 && evoked.nave > 0);
    MNE_COMPARE(evoked.first, -120);
    Covariance noise;
    noise.kind = FIFFV_MNE_NOISE_COV;
    noise.diag = false;
    noise.names = strings_of(covariance["channels"]);
    noise.data = matrix_of(covariance["data"], covariance["rows"].to_integer(), covariance["cols"].to_integer());
    noise.dim = static_cast<std::int32_t>(noise.data.rows());
    noise.nfree = static_cast<std::int32_t>(covariance["nfree"].to_integer());
    noise.projs = raw->info.projs;
    noise.bads = raw->info.bads;
    MNE_VERIFY(noise.data.rows() > 0);

    // The batch dSPM of the example's settings (MEG, loose 0.2, depth 0.8, lambda2 1/9) 0.1 s after the tone
    const Forward forward = Forward(sample_data() / "MEG" / "sample" / "sample_audvis-meg-oct-6-fwd.fif").pick_types(true, false);
    const InverseOperator inverse(evoked.info, forward, noise, 0.2f, 0.8f);
    MinimumNorm batch(inverse, 1.0f / 9.0f, "dSPM");
    const SourceEstimate stc = batch.calculateInverse(evoked, false);
    const Eigen::Index column = std::lround(0.1 * evoked.info.sfreq) - evoked.first;
    MNE_COMPARE(column, Eigen::Index{180});
    const Eigen::VectorXd expected = stc.data.col(column);

    // The estimate follows the covariance the example ends with
    double error = 1.0;
    JSONObject estimate;
    CBORValue binary;
    const auto settled = mne::test::deadline();
    do {
        binary = binary_result(session, "inverse", "evoked_estimate");
        error = relative_error(matrix_of(binary["data"], binary["rows"].to_integer(), 1), expected);
        const auto published = session.result("inverse", "evoked_estimate", "json");
        MNE_VERIFY(published);
        estimate = (*published)["summary"].to_object();
        std::this_thread::sleep_for(100ms);
    } while (error >= kEstimateTolerance && std::chrono::steady_clock::now() < settled);
    const JSONObject& peak = estimate["peak"].to_object();
    Log::info("Auditory Source Estimate: {} averages, {:.4f} s, peak {} vertex {} ({}) {:.6g}, {:.3g} of the batch dSPM", estimate["nave"].to_integer(), estimate["time"].to_double(),
              peak["hemisphere"].to_string(), peak["vertex"].to_integer(), peak["label"].to_string(), peak["value"].to_double(), error);
    MNE_VERIFY2(error < kEstimateTolerance, std::format("{} of the batch dSPM", error).c_str());
    MNE_COMPARE(estimate["nave"].to_integer(), static_cast<std::int64_t>(evoked.nave));
    MNE_VERIFY(std::abs(estimate["time"].to_double() - 60.0 / evoked.info.sfreq) < 1e-6);
    MNE_COMPARE(peak["hemisphere"].to_std_string(), std::string("lh"));
    MNE_COMPARE(peak["vertex"].to_integer(), std::int64_t{70819});
    MNE_COMPARE(peak["label"].to_std_string(), std::string("superiortemporal-lh"));
    Eigen::Index largest = 0;
    expected.cwiseAbs().maxCoeff(&largest);
    MNE_COMPARE(peak["source"].to_integer(), static_cast<std::int64_t>(largest));
    MNE_VERIFY(relative_error(matrix_of(binary["course"], evoked.data.cols(), 1), stc.data.row(largest).transpose()) < kEstimateTolerance);
}

//=============================================================================================================

void TestScanReplay::localizesEegOnlyWithTheAverageReference()
{
    const JSONObject expected = oracle();
    const JSONObject& want = expected["eeg"]["dspm"].to_object();
    MNE_VERIFY(!want.empty());
    // The sample inverse setup on the EEG channels of the MEG and EEG forward solution
    const Expected<std::string> text = read_text_file(resources() / "mne_scan" / "setups" / "scan_sample_inverse.mna");
    MNE_VERIFY(text.has_value());
    std::string eeg = *text;
    for (const auto& [from, to] : {std::pair<std::string, std::string>{"\"channel_types\": \"meg\"", "\"channel_types\": \"eeg\""},
                                   std::pair<std::string, std::string>{"sample_audvis-meg-oct-6-fwd.fif", "sample_audvis-meg-eeg-oct-6-fwd.fif"}}) {
        const std::size_t at = eeg.find(from);
        MNE_VERIFY(at != std::string::npos);
        eeg.replace(at, from.size(), to);
    }
    std::string referenced = eeg;
    const std::string ssp = "\"ssp\": true,";
    const std::size_t at = referenced.find(ssp);
    MNE_VERIFY(at != std::string::npos);
    referenced.insert(at + ssp.size(), " \"eeg_reference\": true,");
    const std::filesystem::path plain = m_dir.file_path("eeg.mna");
    const std::filesystem::path withReference = m_dir.file_path("eeg_reference.mna");
    MNE_VERIFY(write_text_file(plain, eeg).has_value() && write_text_file(withReference, referenced).has_value());

    // Without the projector the estimate is refused with what to do
    const std::string refusal = refusal_of(plain, m_dir.file_path("eeg"));
    Log::info("EEG without the average reference: {} (MNE-Python: {})", refusal, expected["eeg"]["refusal"].to_std_string());
    MNE_VERIFY2(refusal.find("EEG average reference") != std::string::npos && refusal.find("eeg_reference") != std::string::npos, refusal.c_str());

    // With it, MNE-Python's estimate
    ScanSession session(ScanSession::Options{.application = "test_scan_replay",
                                             .version = "3.0.0",
                                             .output_dir = m_dir.file_path("eeg_reference"),
                                             .presets_file = {},
                                             .shared_displays = false,
                                             .timing = false,
                                             .agents_act = true});
    const auto loaded = session.load(withReference);
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    const std::string ran = run_to_end(session);
    MNE_VERIFY2(ran.empty(), ran.c_str());
    JSONObject estimate;
    const auto settled = mne::test::deadline();
    do {
        const auto published = session.result("inverse", "evoked_estimate", "json");
        MNE_VERIFY2(published, published ? "" : published.error().message.c_str());
        estimate = (*published)["summary"].to_object();
        std::this_thread::sleep_for(100ms);
    } while (estimate["nave"].to_integer() != expected["evoked"]["nave"].to_integer() && std::chrono::steady_clock::now() < settled);
    MNE_COMPARE(estimate["nave"].to_integer(), expected["evoked"]["nave"].to_integer());
    const JSONObject& peak = estimate["peak"].to_object();
    const JSONObject& atColumn = want["at_column"].to_object();
    Log::info("EEG dSPM at {:.4f} s: {} vertex {} ({}) {:.6g} (MNE-Python {} vertex {} ({}) {:.6g})", estimate["time"].to_double(), peak["hemisphere"].to_string(), peak["vertex"].to_integer(),
              peak["label"].to_string(), peak["value"].to_double(), atColumn["hemisphere"].to_string(), atColumn["vertex"].to_integer(), atColumn["label"].to_string(),
              atColumn["value"].to_double());
    MNE_VERIFY(std::abs(estimate["time"].to_double() - want["column_time"].to_double()) < 1e-6);
    MNE_COMPARE(peak["hemisphere"].to_std_string(), atColumn["hemisphere"].to_std_string());
    MNE_COMPARE(peak["vertex"].to_integer(), atColumn["vertex"].to_integer());
    MNE_COMPARE(peak["label"].to_std_string(), atColumn["label"].to_std_string());
    for (std::size_t axis = 0; axis < 3; ++axis) {
        MNE_VERIFY(std::abs(peak["position_mm"][axis].to_double() - atColumn["position_mm"][axis].to_double()) <= kPositionToleranceMm);
    }
    MNE_VERIFY2(near(peak["value"].to_double(), atColumn["value"].to_double(), kEstimateTolerance), std::format("{} vs {}", peak["value"].to_double(), atColumn["value"].to_double()).c_str());
    const CBORValue binary = binary_result(session, "inverse", "evoked_estimate");
    const Eigen::MatrixXd values = matrix_of(binary["data"], binary["rows"].to_integer(), 1);
    const Eigen::VectorXd everyHundredth = Eigen::Map<const Eigen::VectorXd, 0, Eigen::InnerStride<100>>(values.data(), (values.rows() + 99) / 100);
    const double error = relative_error(everyHundredth, numbers(want["values_at_column"]));
    Log::info("EEG dSPM values {:.3g} of MNE-Python's", error);
    MNE_VERIFY2(error < kEegValuesTolerance, std::format("{} of MNE-Python's", error).c_str());
}

//=============================================================================================================

void TestScanReplay::localizesInTheVolumeWithFreeOrientations()
{
    const JSONObject expected = oracle();
    const JSONObject& want = expected["volume"].to_object();
    MNE_VERIFY(!want.empty());
    const Expected<std::string> text = read_text_file(resources() / "mne_scan" / "setups" / "scan_sample_inverse.mna");
    MNE_VERIFY(text.has_value() && text->find("\"loose\": 0.2") != std::string::npos);
    const std::string loose = replaced(*text, "sample_audvis-meg-oct-6-fwd.fif", "sample_audvis-meg-vol-7-fwd.fif");
    const std::filesystem::path constrained = m_dir.file_path("volume_loose.mna");
    const std::filesystem::path free = m_dir.file_path("volume_free.mna");
    MNE_VERIFY(write_text_file(constrained, loose).has_value() && write_text_file(free, replaced(loose, "\"loose\": 0.2", "\"loose\": 1.0")).has_value());

    // A volume has no cortical normal: loose 0.2 is refused, as MNE-Python refuses it
    const std::string refusal = refusal_of(constrained, m_dir.file_path("volume_loose"));
    Log::info("Volume with loose 0.2: {} (MNE-Python: {})", refusal, want["refusal"].to_std_string());
    MNE_VERIFY2(refusal.find("volume source space") != std::string::npos && refusal.find("loose 1") != std::string::npos, refusal.c_str());

    // With free orientations, MNE-Python's estimate
    ScanSession session(ScanSession::Options{.application = "test_scan_replay",
                                             .version = "3.0.0",
                                             .output_dir = m_dir.file_path("volume_free"),
                                             .presets_file = {},
                                             .shared_displays = false,
                                             .timing = false,
                                             .agents_act = true});
    const auto loaded = session.load(free);
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    const std::string ran = run_to_end(session);
    MNE_VERIFY2(ran.empty(), ran.c_str());
    JSONObject estimate;
    const auto settled = mne::test::deadline();
    do {
        const auto published = session.result("inverse", "evoked_estimate", "json");
        MNE_VERIFY2(published, published ? "" : published.error().message.c_str());
        estimate = (*published)["summary"].to_object();
        std::this_thread::sleep_for(100ms);
    } while (estimate["nave"].to_integer() != expected["evoked"]["nave"].to_integer() && std::chrono::steady_clock::now() < settled);
    MNE_COMPARE(estimate["nave"].to_integer(), expected["evoked"]["nave"].to_integer());
    const JSONObject& peak = estimate["peak"].to_object();
    Log::info("Volume dSPM at {:.4f} s: source {} vertex {} at [{:.2f} {:.2f} {:.2f}] mm {:.6g} (MNE-Python source {} vertex {} {:.6g})", estimate["time"].to_double(), peak["source"].to_integer(),
              peak["vertex"].to_integer(), peak["position_mm"][std::size_t{0}].to_double(), peak["position_mm"][std::size_t{1}].to_double(), peak["position_mm"][std::size_t{2}].to_double(),
              peak["value"].to_double(), want["source"].to_integer(), want["vertex"].to_integer(), want["value"].to_double());
    MNE_VERIFY(std::abs(estimate["time"].to_double() - want["column_time"].to_double()) < 1e-6);
    MNE_COMPARE(peak["space"].to_std_string(), std::string("volume"));
    MNE_VERIFY(!peak.contains("hemisphere"));
    MNE_COMPARE(peak["source"].to_integer(), want["source"].to_integer());
    MNE_COMPARE(peak["vertex"].to_integer(), want["vertex"].to_integer());
    MNE_COMPARE(peak["frame"].to_std_string(), std::string("MRI (surface RAS)"));
    for (std::size_t axis = 0; axis < 3; ++axis) {
        MNE_VERIFY(std::abs(peak["position_mm"][axis].to_double() - want["position_mm"][axis].to_double()) <= kPositionToleranceMm);
    }
    MNE_VERIFY2(near(peak["value"].to_double(), want["value"].to_double(), kEstimateTolerance), std::format("{} vs {}", peak["value"].to_double(), want["value"].to_double()).c_str());
    const CBORValue binary = binary_result(session, "inverse", "evoked_estimate");
    const Eigen::MatrixXd values = matrix_of(binary["data"], binary["rows"].to_integer(), 1);
    MNE_COMPARE(values.rows(), want["nsource"].to_integer());

    // The source space the window draws the volume with: its sources in the order of the estimate, the source of the
    // peak at the peak's MRI position
    MNE_COMPARE(session.source_space("average").error().code, EngineErrorCode::UnknownData);
    const auto space = session.source_space("inverse");
    MNE_VERIFY2(space, space ? "" : space.error().message.c_str());
    const std::optional<std::vector<std::byte>> spaceBytes = from_base64((*space)["data"].to_string());
    MNE_VERIFY(spaceBytes.has_value());
    const CBORValue decoded = CBORValue::from_cbor(*spaceBytes);
    MNE_COMPARE(std::string(decoded["subject"].to_string()), std::string("sample"));
    MNE_COMPARE(decoded["hemispheres"].to_array().size(), std::size_t{1});
    const CBORValue& grid = decoded["hemispheres"][std::size_t{0}];
    MNE_VERIFY(grid["volume"].to_bool());
    MNE_COMPARE(grid["nuse"].to_integer(), want["nsource"].to_integer());
    const CborByteArray& positions = grid["positions"].to_byte_array();
    MNE_COMPARE(positions.size(), static_cast<std::size_t>(want["nsource"].to_integer()) * 3 * sizeof(float));
    std::array<float, 3> sourcePosition{};
    std::memcpy(sourcePosition.data(), positions.data() + static_cast<std::size_t>(peak["source"].to_integer()) * 3 * sizeof(float), sizeof(sourcePosition));
    for (std::size_t axis = 0; axis < 3; ++axis) {
        MNE_VERIFY2(std::abs(sourcePosition[axis] * 1000.0 - peak["position_mm"][axis].to_double()) <= kPositionToleranceMm,
                    std::format("axis {}: {} mm in the source space, {} mm at the peak", axis, sourcePosition[axis] * 1000.0, peak["position_mm"][axis].to_double()).c_str());
    }
    const Eigen::VectorXd everyFiftieth = Eigen::Map<const Eigen::VectorXd, 0, Eigen::InnerStride<50>>(values.data(), (values.rows() + 49) / 50);
    const double error = relative_error(everyFiftieth, numbers(want["values_at_column"]));
    Log::info("Volume dSPM values {:.3g} of MNE-Python's", error);
    MNE_VERIFY2(error < kEstimateTolerance, std::format("{} of MNE-Python's", error).c_str());
}

MNE_TEST_MAIN(TestScanReplay, MNE_TEST(findsThePeaksOfEvokedResponses), MNE_TEST(placesThePeakOfAnEstimate), MNE_TEST(replaysTheSampleRecordingLikeMnePython),
              MNE_TEST(localizesTheAuditoryExampleAfterTheTone), MNE_TEST(localizesEegOnlyWithTheAverageReference),
              MNE_TEST(localizesInTheVolumeWithFreeOrientations))
