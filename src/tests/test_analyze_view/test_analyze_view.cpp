//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_analyze_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the view of MNE Analyze that MNE Inspect had: playback through time, several estimates, the surfaces,
 *           the BEM layers, sensors and digitizer points by kind, and the MEG and EEG fields on the helmet and the scalp.
 *
 * The fields are checked against mne.make_field_map(origin="auto", mode="accurate"): the expected values were generated
 * with MNE-Python 1.13 (data/make_field_oracle.py) on the surfaces MNE-Python takes, in the frames MNE Analyze places
 * them in.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <analyze_commands.h>
#include <analyze_session.h>

#include <mne/base/json.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/engine/command_registry.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_job.h>
#include <mne/viz/brain/brain_data_loader.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/sensorfieldmapper.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

std::filesystem::path data(const std::string& relative)
{
    return resource_path("data") / path_from_utf8(relative);
}

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

/**
 * @return The largest difference of a field from MNE-Python's at MNE-Python's vertices, the first of the subdivided
 * surface, relative to the largest value of MNE-Python's.
 */
double relative_error(const Eigen::VectorXf& field, const JSONArray& expected)
{
    if (field.size() < std::ssize(expected)) {
        return 1e9;
    }
    double largest = 0.0;
    double error = 0.0;
    for (Eigen::Index i = 0; i < std::ssize(expected); ++i) {
        const double value = expected.at(static_cast<std::size_t>(i)).to_double();
        largest = std::max(largest, std::abs(value));
        error = std::max(error, std::abs(static_cast<double>(field(i)) - value));
    }
    return largest > 0.0 ? error / largest : 1e9;
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests the view of MNE Analyze.
 */
class TestAnalyzeView
{
public:
    void testPlaybackSteps();
    void testPlaybackCommand();
    void testEstimatesSwitch();
    void testFieldMatchesMakeFieldMap();
    void testViewCommands();
    void testConnectivityNetwork();
};

//=============================================================================================================

void TestAnalyzeView::testPlaybackSteps()
{
    // 600 samples a second from -0.1 to 0.4 s: closed forms of the two rates, loop and the end
    const AnalyzeTimeline timeline{-0.1, 0.4, 1.0 / 600.0, "estimate"};
    AnalyzeViewState view;
    view.time = 0.0;
    view.speed = 1.0;
    view.realtime = true;
    MNE_VERIFY(std::abs(analyze_playback_step(view, timeline, 0.05).time - 0.05) < 1e-12);
    view.speed = 0.25;
    MNE_VERIFY(std::abs(analyze_playback_step(view, timeline, 0.2).time - 0.05) < 1e-12);
    // Out of real time: 30 samples a second times the speed
    view.realtime = false;
    view.speed = 2.0;
    MNE_VERIFY(std::abs(analyze_playback_step(view, timeline, 0.5).time - 30.0 * 2.0 * 0.5 / 600.0) < 1e-12);
    // Past the end: over again from the start (the sample after the last is the first), or stop at the last
    view.realtime = true;
    view.speed = 1.0;
    view.time = 0.39;
    view.loop = true;
    const AnalyzePlaybackStep looped = analyze_playback_step(view, timeline, 0.02);
    MNE_VERIFY(!looped.ended && std::abs(looped.time - (-0.1 + (0.41 - 0.4 - 1.0 / 600.0))) < 1e-12);
    view.loop = false;
    const AnalyzePlaybackStep stopped = analyze_playback_step(view, timeline, 0.02);
    MNE_VERIFY(stopped.ended && stopped.time == 0.4);
    // A time outside the timeline starts at its first sample
    view.time = 2.0;
    MNE_COMPARE(analyze_playback_step(view, timeline, 0.01).time, -0.1);
}

//=============================================================================================================

void TestAnalyzeView::testPlaybackCommand()
{
    viz::Application application(analyze_application_description());
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session);
    // Nothing to play without an estimate or evoked responses
    MNE_COMPARE(application.run("analyze.view.playback", JSONObject{{"playing", true}}).error().code, std::string("not_found"));
    MNE_VERIFY(!application.run("analyze.view.playback", JSONObject{{"speed", 8.0}}).has_value());
    const std::filesystem::path evoked = data("MNE-sample-data/MEG/sample/sample_audvis-ave.fif");
    if (!std::filesystem::exists(evoked)) {
        MNE_SKIP("the MNE sample data is not in resources/data");
    }
    MNE_VERIFY(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(evoked)}}).has_value());
    const std::optional<AnalyzeTimeline> timeline = session.timeline();
    MNE_VERIFY(timeline && timeline->source == "evoked" && std::abs(timeline->tstep - 1.0 / 600.614990234375) < 1e-6);
    MNE_VERIFY(application.run("analyze.view.playback", JSONObject{{"playing", true}, {"speed", 0.5}, {"realtime", true}, {"loop", false}}).has_value());
    MNE_VERIFY(session.view().playing && session.view().speed == 0.5);
    // Half a second of the clock at half speed is a quarter second of the data, and not undoable
    const double start = session.view().time;
    MNE_VERIFY(session.advance_playback(0.5));
    MNE_VERIFY(std::abs(session.view().time - start - 0.25) < 1e-9);
    // Played to the end, it stops there; played again, it starts over
    MNE_VERIFY(session.advance_playback(10.0));
    MNE_VERIFY(!session.view().playing && std::abs(session.view().time - timeline->tmax) < 1e-9);
    MNE_VERIFY(!session.advance_playback(0.1));
    MNE_VERIFY(application.run("analyze.view.playback", JSONObject{{"playing", true}}).has_value());
    MNE_VERIFY(std::abs(session.view().time - timeline->tmin) < 1e-9);
    // Undo takes back the commands, not the playing
    MNE_VERIFY(application.run("edit.undo").has_value());
    MNE_VERIFY(!session.view().playing);
    MNE_VERIFY(application.run("edit.undo").has_value());
    MNE_VERIFY(!session.view().playing && session.view().speed == 1.0 && !session.view().realtime && session.view().loop);
    // A session opens paused, at the speed it was saved with
    AnalyzeViewState saved = session.view();
    saved.playing = true;
    saved.speed = 2.0;
    AnalyzeViewState read;
    read.merge(saved.to_json());
    MNE_VERIFY(!read.playing && read.speed == 2.0);
}

//=============================================================================================================

void TestAnalyzeView::testEstimatesSwitch()
{
    const std::filesystem::path first = data("MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-lh.stc");
    const std::filesystem::path second = data("MNE-sample-data/MEG/sample/sample_audvis-eeg-lh.stc");
    if (!std::filesystem::exists(first) || !std::filesystem::exists(second)) {
        MNE_SKIP("the MNE sample data is not in resources/data");
    }
    viz::Application application(analyze_application_description());
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session);
    // An .stc names no subject: these are the sample subject's, as the window finds them beside the measurement
    MNE_VERIFY(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(first)}, {"subject", "sample"}}).has_value());
    const std::string firstId = session.files().front().id;
    MNE_VERIFY(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(second)}, {"subject", "sample"}}).has_value());
    const auto shows = [&session](const std::filesystem::path& file) {
        return session.estimate() != nullptr && session.estimate()->files[0].filename() == file.filename() && !session.estimate()->files[1].empty();
    };
    MNE_VERIFY(shows(second));
    // The first estimate again, both hemispheres; undo shows the second
    const CommandOutcome shown = application.run("analyze.results.show_estimate", JSONObject{{"id", firstId}});
    MNE_VERIFY(shown.has_value());
    MNE_VERIFY(shows(first));
    MNE_COMPARE(shown->to_object()["files"].to_array().size(), std::size_t(2));
    MNE_VERIFY(application.run("edit.undo").has_value());
    MNE_VERIFY(shows(second));
    MNE_VERIFY(application.run("edit.redo").has_value());
    MNE_VERIFY(shows(first));
    MNE_COMPARE(application.run("analyze.results.show_estimate", JSONObject{{"id", "f99"}}).error().code, std::string("not_found"));
}

//=============================================================================================================

void TestAnalyzeView::testFieldMatchesMakeFieldMap()
{
    const std::filesystem::path meg = data("MNE-sample-data/MEG/sample");
    const std::filesystem::path subjects = data("MNE-sample-data/subjects");
    if (!std::filesystem::exists(meg / "sample_audvis-ave.fif") || !std::filesystem::exists(subjects / "sample" / "bem" / "sample-5120-5120-5120-bem.fif")) {
        MNE_SKIP("the MNE sample data is not in resources/data");
    }
    const JSONDocument oracle = read_json(DATA_DIR "/field_oracle.json");
    const int sample = static_cast<int>(oracle["sample"].to_integer());
    // As the brain scene of MNE Analyze: the evoked responses, the head surface mne.get_head_surf takes in MRI
    // coordinates, the helmet of the measurement moved to MRI with the head to MRI transform
    const Evoked evoked = viz::BrainDataLoader::loadEvoked(meg / "sample_audvis-ave.fif", 0);
    MNE_VERIFY(!evoked.empty() && std::abs(evoked.times(sample) - oracle["time"].to_double()) < 1e-6);
    const Expected<BEMSurface> head = read_analyze_head_surface(subjects, "sample");
    MNE_VERIFY(head.has_value());
    MNE_COMPARE(static_cast<std::int64_t>(head->rr.rows()), oracle["head_vertices"].to_integer());
    MNE_COMPARE(head->coord_frame, FIFFV_COORD_MRI);
    const Expected<Transform> headToMri = read_trans(meg / "sample_audvis_raw-trans.fif", FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    MNE_VERIFY(headToMri.has_value());
    // Both are split for the field to be smooth, MNE-Python's vertices first
    auto scalp = std::make_shared<viz::BrainSurface>();
    scalp->fromBemSurface(*head, viz::Color::white(), viz::SensorFieldMapper::kMinFieldVertices);
    MNE_COMPARE(scalp->vertexPositions().rows(), Eigen::Index(4 * 2562 - 6));
    viz::BrainDataLoader::SensorLoadResult sensors = viz::BrainDataLoader::loadSensors(meg / "sample_audvis-ave.fif");
    MNE_VERIFY(sensors.helmetSurface != nullptr);
    // The helmet of MNE-Python's get_meg_helmet_surf, vertex for vertex, where it lies in the MRI
    sensors.helmetSurface->applyTransform(headToMri->trans);
    const Eigen::MatrixX3f helmetMri = sensors.helmetSurface->vertexPositions();
    MNE_COMPARE(oracle["helmet_frame"].to_integer(), static_cast<std::int64_t>(FIFFV_COORD_MRI));
    const JSONArray helmetRr = oracle["helmet_rr_mri"].to_array();
    MNE_VERIFY(static_cast<std::size_t>(helmetMri.rows()) >= static_cast<std::size_t>(viz::SensorFieldMapper::kMinFieldVertices));
    double helmetOffset = 0.0;
    for (std::size_t v = 0; v < helmetRr.size() && static_cast<Eigen::Index>(v) < helmetMri.rows(); ++v) {
        const JSONArray xyz = helmetRr.at(v).to_array();
        helmetOffset = std::max(helmetOffset, (Eigen::Vector3d(xyz.at(0).to_double(), xyz.at(1).to_double(), xyz.at(2).to_double()) - helmetMri.row(static_cast<Eigen::Index>(v)).transpose().cast<double>()).norm());
    }
    MNE_VERIFY2(helmetOffset < 1e-5, std::format("the helmet lies up to {:.2e} m from MNE-Python's", helmetOffset).c_str());
    const std::map<std::string, std::shared_ptr<viz::BrainSurface>> surfaces{{"bem_head", scalp}, {"sens_surface_meg", sensors.helmetSurface}};
    const auto mapped = [&evoked, sample](const std::shared_ptr<Eigen::MatrixXf>& mapping, const Eigen::VectorXi& pick) {
        Eigen::VectorXf measured(pick.size());
        for (Eigen::Index i = 0; i < pick.size(); ++i) {
            measured(i) = static_cast<float>(evoked.data(pick(i), sample));
        }
        return Eigen::VectorXf(*mapping * measured);
    };
    for (const bool onScalp : {false, true}) {
        viz::SensorFieldMapper mapper;
        mapper.setEvoked(evoked);
        mapper.setMegFieldMapOnHead(onScalp);
        MNE_VERIFY(mapper.buildMapping(surfaces, *headToMri, true));
        MNE_COMPARE(static_cast<std::int64_t>(mapper.megPick().size()), oracle["meg_channels"].to_integer());
        const double meg_error = relative_error(mapped(mapper.megMapping(), mapper.megPick()), oracle[onScalp ? "meg_on_head" : "meg_on_helmet"].to_array());
        MNE_VERIFY2(meg_error < 1e-3, std::format("MEG on the {}: {:.2e} of the largest value off MNE-Python", onScalp ? "scalp" : "helmet", meg_error).c_str());
        if (!onScalp) {
            MNE_COMPARE(static_cast<std::int64_t>(mapper.eegPick().size()), oracle["eeg_channels"].to_integer());
            const double eeg_error = relative_error(mapped(mapper.eegMapping(), mapper.eegPick()), oracle["eeg_on_head"].to_array());
            MNE_VERIFY2(eeg_error < 1e-3, std::format("EEG on the scalp: {:.2e} of the largest value off MNE-Python", eeg_error).c_str());
        }
    }
}

//=============================================================================================================

void TestAnalyzeView::testViewCommands()
{
    viz::Application application(analyze_application_description());
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session);
    // Every surface, the shadings, BEM layers and colour, sensors and digitizer points by kind, and the fields
    MNE_COMPARE(analyze_surface_types().size(), std::size_t(6));
    for (const std::string& surface : analyze_surface_types()) {
        MNE_VERIFY(application.run("analyze.view.surface", JSONObject{{"surface", surface}}).has_value());
    }
    MNE_VERIFY(!application.run("analyze.view.surface", JSONObject{{"surface", "flat"}}).has_value());
    MNE_VERIFY(application.run("analyze.view.shading", JSONObject{{"target", "bem"}, {"shading", "xray"}}).has_value());
    MNE_VERIFY(application.run("analyze.view.bem_layer", JSONObject{{"layer", "outer_skull"}, {"visible", false}}).has_value());
    MNE_VERIFY(application.run("analyze.view.bem_color", JSONObject{{"color", "fixed"}}).has_value());
    MNE_VERIFY(application.run("analyze.view.sensors", JSONObject{{"type", "meg"}, {"visible", false}}).has_value());
    MNE_VERIFY(application.run("analyze.view.digitizer", JSONObject{{"kind", "extra"}, {"visible", false}}).has_value());
    const AnalyzeViewState& view = session.view();
    MNE_VERIFY(view.surface == "smoothwm" && view.bem_shading == "xray" && view.cortex_shading == "standard" && view.bem_color == "fixed");
    MNE_VERIFY(!view.bem_layers.at("outer_skull") && view.bem_layers.at("head") && !view.sensor_types.at("meg") && view.sensor_types.at("eeg"));
    MNE_VERIFY(!view.digitizer_kinds.at("extra") && view.digitizer_kinds.at("cardinal"));
    // The scalp shows one field: the EEG field moves the MEG field to the helmet, and the other way round
    MNE_VERIFY(application.run("analyze.view.field", JSONObject{{"meg_surface", "scalp"}}).has_value());
    MNE_VERIFY(application.run("analyze.view.field", JSONObject{{"eeg", true}}).has_value());
    MNE_VERIFY(view.field_eeg && view.field_meg_surface == "helmet");
    MNE_VERIFY(application.run("analyze.view.field", JSONObject{{"meg_surface", "scalp"}, {"contours", false}}).has_value());
    MNE_VERIFY(!view.field_eeg && view.field_meg_surface == "scalp" && !view.field_contours);
    MNE_VERIFY(!application.run("analyze.view.field", JSONObject{{"eeg", true}, {"meg_surface", "scalp"}}).has_value());
    // Several views, each from its own direction
    MNE_VERIFY(application.run("analyze.view.views", JSONObject{{"count", 4}}).has_value());
    MNE_VERIFY(application.run("analyze.view.viewport", JSONObject{{"index", 3}, {"preset", "caudal"}}).has_value());
    MNE_VERIFY(!application.run("analyze.view.views", JSONObject{{"count", 5}}).has_value());
    MNE_VERIFY(view.views == 4 && view.viewport_presets[3] == "caudal" && view.viewport_presets[0] == "lateral");
    // A session keeps them, and undo takes each back
    AnalyzeViewState read;
    read.merge(view.to_json());
    MNE_VERIFY(read.to_json() == view.to_json());
    for (int i = 0; i < 16; ++i) {
        MNE_VERIFY(application.run("edit.undo").has_value());
    }
    MNE_VERIFY(session.view().to_json() == AnalyzeViewState().to_json());
}

//=============================================================================================================

void TestAnalyzeView::testConnectivityNetwork()
{
    const std::filesystem::path meg = data("MNE-sample-data/MEG/sample");
    if (!std::filesystem::exists(meg / "sample_audvis-meg-oct-6-meg-inv.fif")) {
        MNE_SKIP("the MNE sample data is not in resources/data");
    }
    viz::Application application(analyze_application_description());
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session);
    MNE_COMPARE(application.run("analyze.connectivity.compute", JSONObject{{"events", JSONArray{1}}}).error().code, std::string("not_found"));
    MNE_VERIFY(session.open_subject(data("MNE-sample-data/subjects"), "sample").has_value());
    MNE_VERIFY(session.open_file(meg / "sample_audvis-ave.fif").has_value());
    MNE_VERIFY(session.open_file(meg / "sample_audvis-meg-oct-6-meg-inv.fif").has_value());
    MNE_VERIFY(session.apply_inverse("dSPM", 3.0, 0).has_value());
    const std::vector<std::string> labels{"superiortemporal-lh", "superiortemporal-rh", "transversetemporal-lh", "lateraloccipital-lh"};
    MNE_VERIFY(session.extract_label_courses(labels, {"mean_flip"}).has_value());
    // Of the averaged time courses alone there is no spectral connectivity: it needs the single trials (AN-004)
    const CommandOutcome averaged = application.run("analyze.connectivity.compute", JSONObject{{"events", JSONArray{1}}});
    MNE_VERIFY(!averaged && averaged.error().code == "not_found" && averaged.error().message.contains("single trials"));
    // Over the epochs of the raw data, its nodes at the labels' centroids on the white matter surface
    MNE_VERIFY(session.open_file(meg / "sample_audvis_raw.fif").has_value());
    MNE_COMPARE(application.run("analyze.connectivity.compute", JSONObject{{"events", JSONArray{1}}, {"fmin", 13.0}, {"fmax", 8.0}}).error().code, std::string("invalid_params"));
    const CommandOutcome started = application.run("analyze.connectivity.compute", JSONObject{{"events", JSONArray{1}}, {"method", "plv"}, {"mode", "fourier"}});
    MNE_VERIFY(started.has_value());
    const std::string job = (*started)["job"].to_std_string();
    std::optional<viz::JobStatus> status;
    for (int wait = 0; wait < 60000 && (!status || status->state == viz::JobState::Running); ++wait) {
        application.process_posted();
        status = application.job(job);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    MNE_VERIFY2(status && status->state == viz::JobState::Done, status ? status->error_message.c_str() : "no job");
    const JSONObject result = status->result.to_object();
    MNE_COMPARE(result["labels"].to_array().size(), labels.size());
    MNE_COMPARE(result["pairs"].to_array().size(), labels.size() * (labels.size() - 1) / 2);
    MNE_VERIFY(result["epochs"].to_integer() >= 10 && result["freqs"].to_array().size() == 4);
    for (const JSONValue& pair : result["pairs"].to_array()) {
        MNE_VERIFY(pair["weight"].to_double() > 0.0 && pair["weight"].to_double() < 1.0);
    }
    // The nodes lie in the MRI, the superior temporal ones lateral of the midline on their side
    const ConnectivityNetwork& network = *session.network();
    MNE_COMPARE(network.frame(), static_cast<std::int32_t>(FIFFV_COORD_MRI));
    MNE_VERIFY(network.nodes()[0].position().x() < -0.03f && network.nodes()[1].position().x() > 0.03f);
    MNE_VERIFY(application.run("analyze.view.network", JSONObject{{"threshold", 0.8}, {"colormap", "plasma"}}).has_value());
    MNE_VERIFY(session.view().network_threshold == 0.8 && session.view().network_colormap == "plasma");
    // New label time courses make the network go
    MNE_VERIFY(session.extract_label_courses({"superiortemporal-lh"}, {"mean"}).has_value());
    MNE_VERIFY(session.network() == nullptr);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestAnalyzeView, MNE_TEST(testPlaybackSteps), MNE_TEST(testPlaybackCommand), MNE_TEST(testEstimatesSwitch), MNE_TEST(testFieldMatchesMakeFieldMap),
              MNE_TEST(testViewCommands), MNE_TEST(testConnectivityNetwork))
