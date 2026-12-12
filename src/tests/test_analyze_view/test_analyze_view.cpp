//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_analyze_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the view of MNE Analyze that MNE Inspect had: playback through time and several estimates.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <analyze_commands.h>
#include <analyze_session.h>

#include <mne/base/json.h>
#include <mne/engine/command_registry.h>
#include <mne/viz/app/application.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <filesystem>
#include <optional>
#include <string>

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
    MNE_VERIFY(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(first)}}).has_value());
    const std::string firstId = session.files().front().id;
    MNE_VERIFY(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(second)}}).has_value());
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
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestAnalyzeView, MNE_TEST(testPlaybackSteps), MNE_TEST(testPlaybackCommand), MNE_TEST(testEstimatesSwitch))
