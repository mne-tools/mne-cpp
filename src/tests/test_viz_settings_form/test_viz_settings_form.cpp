//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_settings_form.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests SettingsForm, the toolkit-neutral description of settings panels, without Qt.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/forms/settings_form.h>
#include <mne/viz/host/settings_store.h>
#include <mne/viz/models/item_list.h>
#include <mne/viz/models/item_tree.h>
#include <mne/viz/panels/bids_panel.h>
#include <mne/viz/panels/coregistration_panel.h>
#include <mne/viz/panels/dipole_fit_panel.h>
#include <mne/viz/panels/hpi_panel.h>
#include <mne/viz/panels/project_panel.h>
#include <mne/viz/panels/artifact_panel.h>
#include <mne/viz/panels/averaging_panel.h>
#include <mne/viz/panels/apply_to_panel.h>
#include <mne/viz/panels/average_selection_panel.h>
#include <mne/viz/panels/compensator_panel.h>
#include <mne/viz/panels/connectivity_panel.h>
#include <mne/viz/panels/control_3d_panel.h>
#include <mne/viz/panels/filter_settings_panel.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/text_metrics.h>
#include <mne/viz/panels/covariance_panel.h>
#include <mne/viz/panels/forward_panel.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/viz/panels/minimum_norm_panel.h>
#include <mne/viz/panels/modality_selection_panel.h>
#include <mne/viz/panels/projectors_panel.h>
#include <mne/viz/panels/raw_view_panel.h>
#include <mne/viz/panels/scaling_panel.h>
#include <mne/viz/panels/sphara_panel.h>
#include <mne/viz/panels/time_frequency_panel.h>
#include <mne/viz/panels/trigger_detection_panel.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

void test_fields_and_values()
{
    SettingsForm form("Averaging");
    form.add_int("trials", "Number of trials", 10, 1, 100, 1, " trials", "General");
    form.add_double("prestim", "Pre-stimulus", 0.1, 0.0, 1.0, 0.01, 2, " s", "General");
    form.add_bool("baseline", "Baseline correction", false, "Baseline");
    form.add_choice("mode", "Mode", {{"mean", "Mean"}, {"median", "Median"}}, "median");
    form.add_text("name", "Name", "avg");
    form.add_action("reset", "Reset");
    form.add_custom("trials_view");
    CHECK(form.title() == "Averaging" && form.fields().size() == 7);
    CHECK((form.groups() == std::vector<std::string>{"General", "Baseline", ""}));

    // Defaults; actions and custom fields hold no value
    CHECK(form.get<int>("trials") == 10 && form.get<double>("prestim") == 0.1 && !form.get<bool>("baseline"));
    CHECK(form.get<std::string>("mode") == "median" && form.get<std::string>("name") == "avg");
    CHECK(!form.value("reset") && !form.value("trials_view") && !form.value("missing"));
    // Ints read as doubles; the wrong type gives the fallback
    CHECK(form.get<double>("trials") == 10.0 && form.get<int>("prestim", -1) == -1);

    // Numbers are clamped and rounded, choices must exist, types must fit
    CHECK(form.set_value("trials", 500) && form.get<int>("trials") == 100);
    CHECK(form.set_value("trials", 7.6) && form.get<int>("trials") == 8);
    CHECK(!form.set_value("trials", 8));
    CHECK(form.set_value("prestim", -2) && form.get<double>("prestim") == 0.0);
    CHECK(!form.set_value("mode", std::string("max")) && form.get<std::string>("mode") == "median");
    CHECK(!form.set_value("baseline", 1) && !form.set_value("missing", true));

    // Ranges and choices change; values follow
    form.set_range("trials", 20, 50);
    CHECK(form.get<int>("trials") == 20 && form.field("trials")->minimum == 20.0);
    form.set_range("trials", 30, 10);
    CHECK(form.field("trials")->maximum == 30.0);
    form.set_choices("mode", {{"mean", "Mean"}});
    CHECK(form.get<std::string>("mode") == "mean");
    form.set_label("trials", "Trials");
    CHECK(form.field("trials")->label == "Trials");

    // Bulk values and reset
    form.set_values({{"baseline", true}, {"name", std::string("evoked")}, {"unknown", 3}});
    CHECK(form.get<bool>("baseline") && form.get<std::string>("name") == "evoked");
    CHECK(form.values().size() == 5);
    form.reset();
    CHECK(!form.get<bool>("baseline") && form.get<std::string>("name") == "avg" && form.get<int>("trials") == 30);

    // A field with the key of another replaces it
    form.add_bool("name", "Named", true);
    CHECK(form.fields().size() == 7 && form.get<bool>("name"));
}

void test_conditions()
{
    SettingsForm form;
    form.add_bool("baseline", "Baseline correction", false);
    SettingField from;
    from.key = "from";
    from.kind = SettingField::Kind::Int;
    from.enabled_if = "baseline";
    from.visible_if = "!hidden";
    form.add(from);
    form.add_bool("hidden", "Hide", false);
    CHECK(!form.is_enabled("from") && form.is_visible("from"));
    form.set_value("baseline", true);
    form.set_value("hidden", true);
    CHECK(form.is_enabled("from") && !form.is_visible("from"));
    CHECK(form.is_enabled("baseline") && !form.is_enabled("missing"));
}

void test_flags()
{
    SettingsForm form;
    form.add_flag("offline");
    SettingField compute;
    compute.key = "compute";
    compute.kind = SettingField::Kind::Action;
    compute.visible_if = "offline";
    form.add(compute);
    form.add_bool("baseline", "Baseline correction", false);

    // A flag holds a value conditions read, but is neither shown nor stored
    const SettingField* flag = form.field("offline");
    CHECK(flag && flag->kind == SettingField::Kind::Bool && flag->hidden && !flag->persistent);
    CHECK(!form.is_visible("offline") && !form.is_visible("compute"));
    CHECK(form.set_value("offline", true) && form.get<bool>("offline"));
    CHECK(form.is_visible("compute") && !form.is_visible("offline"));
    CHECK(form.add_flag("live", true).default_value == SettingValue(true) && form.get<bool>("live"));
    // Ordinary fields are shown and stored
    CHECK(!form.field("baseline")->hidden && form.field("baseline")->persistent && form.is_visible("baseline"));
}

void test_listeners()
{
    SettingsForm form;
    form.add_int("n", "N", 1, 0, 10);
    form.add_action("go", "Go");
    std::vector<std::pair<std::string, std::optional<SettingValue>>> heard;
    std::vector<std::string> changedFields;
    const int id = form.add_listener([&heard](const std::string& key, const std::optional<SettingValue>& value) {
        heard.emplace_back(key, value);
    });
    form.add_structure_listener([&changedFields](const std::string& key) {
        changedFields.push_back(key);
    });

    form.set_value("n", 5);
    form.set_value("n", 5);
    form.trigger("go");
    form.trigger("n");
    CHECK(heard.size() == 2 && heard[0].first == "n" && heard[0].second == SettingValue(5));
    CHECK(heard[1].first == "go" && !heard[1].second);

    // A range change that clamps the value is heard by both kinds of listeners
    form.set_range("n", 0, 3);
    CHECK(heard.size() == 3 && heard[2].second == SettingValue(3));
    form.add_bool("flag", "Flag", false);
    CHECK((changedFields == std::vector<std::string>{"n", "flag"}));

    form.remove_listener(id);
    form.set_value("n", 1);
    CHECK(heard.size() == 3);
}

void test_info_paths_colors_and_removal()
{
    SettingsForm form;
    std::vector<std::string> structure;
    form.add_structure_listener([&structure](const std::string& key) {
        structure.push_back(key);
    });
    const SettingField& info = form.add_info("status", "Status", "idle");
    CHECK(info.kind == SettingField::Kind::Info && !info.persistent && form.get<std::string>("status") == "idle");
    form.set_tone("status", SettingField::Tone::Negative);
    CHECK(form.field("status")->tone == SettingField::Tone::Negative);
    CHECK(form.set_value("status", std::string("failed")) && form.get<std::string>("status") == "failed");

    form.add_path("bem", "BEM", "/data/bem.fif", "FIFF files (*.fif)");
    form.add_directory("subjects", "Subjects", "/data/subjects");
    CHECK(form.field("bem")->file_filter == "FIFF files (*.fif)" && form.field("subjects")->kind == SettingField::Kind::Directory);

    // Colours are "#rrggbb" or "#rrggbbaa"
    form.add_color("color", "Colour", "#ff0000");
    CHECK(form.get<std::string>("color") == "#ff0000");
    CHECK(form.set_value("color", std::string("#00ff0080")));
    CHECK(!form.set_value("color", std::string("red")) && !form.set_value("color", std::string("#12345g")));
    CHECK(form.get<std::string>("color") == "#00ff0080");

    // Removing a field drops its value and tells the hosts
    CHECK(form.remove("bem") && !form.remove("bem"));
    CHECK(!form.field("bem") && !form.value("bem"));
    CHECK((structure == std::vector<std::string>{"status", "status", "bem", "subjects", "color", "bem"}));
}

void test_compensator_panel()
{
    std::vector<mne::Compensation> comps(3);
    comps[0].kind = 1;
    comps[1].kind = 2;
    comps[2].kind = 3;
    std::vector<int> chosen;
    CompensatorPanel panel;
    CHECK(panel.id() == "CompensatorView" && panel.title() == "Compensators" && panel.width() == 330);
    panel.set_selection_callback([&chosen](int to) {
        chosen.push_back(to);
    });
    panel.set_compensators(comps);
    CHECK(panel.form().fields().size() == 3 && chosen.empty());

    // At most one grade is on
    panel.form().set_value(CompensatorPanel::field_key(2), true);
    panel.form().set_value(CompensatorPanel::field_key(3), true);
    CHECK(panel.selected() == 3 && !panel.form().get<bool>(CompensatorPanel::field_key(2)));
    panel.form().set_value(CompensatorPanel::field_key(3), false);
    CHECK((chosen == std::vector<int>{2, 3, 0}) && panel.selected() == 0);
    panel.select(2);

    // The chosen grade is remembered and chosen again with the next data
    MemorySettingsStore store;
    panel.save(store, "app");
    CHECK(store.read_string("app/CompensatorView/active", {}) == "1:0,2:1,3:0");
    CompensatorPanel restored;
    restored.load(store, "app");
    restored.set_selection_callback([&chosen](int to) {
        chosen.push_back(to);
    });
    restored.set_compensators(comps);
    CHECK(restored.selected() == 2 && chosen.back() == 2 && restored.form().get<bool>(CompensatorPanel::field_key(2)));

    // New data replace the check boxes
    restored.set_compensators({comps[0]});
    CHECK(restored.form().fields().size() == 1 && restored.selected() == 0);
}

void test_projectors_panel()
{
    mne::Projection eeg;
    eeg.active = true;
    eeg.desc = "Average EEG = reference";
    mne::Projection ecg;
    ecg.active = false;
    ecg.desc = "ECG\nline";
    std::vector<std::vector<bool>> reported;
    ProjectorsPanel panel;
    panel.set_selection_callback([&reported](const std::vector<mne::Projection>& projs) {
        reported.emplace_back();
        for (const mne::Projection& proj : projs) {
            reported.back().push_back(proj.active);
        }
    });
    panel.set_projectors({eeg, ecg});
    CHECK(panel.form().fields().size() == 3 && !panel.form().get<bool>(ProjectorsPanel::kAllKey));
    CHECK((reported.back() == std::vector<bool>{true, false}));

    panel.form().set_value(ProjectorsPanel::field_key(1), true);
    CHECK(panel.form().get<bool>(ProjectorsPanel::kAllKey) && (reported.back() == std::vector<bool>{true, true}));
    panel.form().set_value(ProjectorsPanel::kAllKey, false);
    CHECK(!panel.form().get<bool>(ProjectorsPanel::field_key(0)) && (reported.back() == std::vector<bool>{false, false}));
    panel.set_active(1, true);

    // Remembered by description, which may contain the separators
    MemorySettingsStore store;
    panel.save(store, "app/");
    ProjectorsPanel restored;
    restored.load(store, "app");
    restored.set_projectors({eeg, ecg});
    CHECK(!restored.projectors()[0].active && restored.projectors()[1].active);

    // Modes reach the panel
    restored.set_gui_mode(Panel::GuiMode::Clinical);
    restored.set_processing_mode(Panel::ProcessingMode::Offline);
    CHECK(restored.gui_mode() == Panel::GuiMode::Clinical && restored.processing_mode() == Panel::ProcessingMode::Offline);
}

void test_forward_panel()
{
    ForwardPanel panel;
    CHECK(panel.id() == "FwdSettingsView" && !panel.atlas_loaded() && panel.clustering() && panel.cluster_sources() == 200);
    int computations = 0;
    std::vector<bool> clusterings;
    ForwardPanel::Callbacks callbacks;
    callbacks.compute = [&computations] {
        ++computations;
    };
    callbacks.clustering_changed = [&clusterings](bool on) {
        clusterings.push_back(on);
    };
    panel.set_callbacks(std::move(callbacks));

    // States show as toned text
    panel.set_status(static_cast<int>(ForwardPanel::Status::NotClustered));
    CHECK(panel.form().get<std::string>("status") == "Not Clustered" && panel.form().field("status")->tone == SettingField::Tone::Warning);
    panel.set_status(42);
    CHECK(panel.form().get<std::string>("status") == "Finished" && panel.form().field("status")->tone == SettingField::Tone::Positive);

    panel.set_solution_information(1, FIFFV_COORD_MRI, 8000, 306, 2);
    CHECK(panel.form().get<std::string>("sourceOrientation") == "free" && panel.form().get<std::string>("coordinateFrame") == "MRI Space");
    CHECK(panel.form().get<std::string>("sources") == "8000");

    // Without an atlas clustering cannot be switched on
    panel.form().set_value("cluster", false);
    panel.form().set_value("cluster", true);
    CHECK(!panel.clustering() && (clusterings == std::vector<bool>{false}));
    CHECK(panel.form().field("atlasStatus")->tone == SettingField::Tone::Warning);
    CHECK(!panel.set_atlas_directory("/nonexistent-atlas-directory"));

    // Range and the compute button
    panel.form().set_value("clusterSources", 5000);
    CHECK(panel.cluster_sources() == 999);
    panel.form().trigger("compute");
    CHECK(computations == 1);
    // Nothing of the forward panel is stored
    MemorySettingsStore store;
    panel.save(store, "app");
    CHECK(store.values().empty());
}

void test_processing_panels()
{
    // Covariance: whole seconds of samples, reported only on user changes
    CovariancePanel covariance;
    std::vector<int> samples;
    covariance.set_samples_callback([&samples](int value) {
        samples.push_back(value);
    });
    covariance.set_minimum_samples(1000);
    covariance.set_samples(90000);
    CHECK(covariance.samples() == 60000 && samples.empty());
    covariance.form().set_value("samples", 2000);
    CHECK((samples == std::vector<int>{2000}));

    // Time-frequency: trial and row together
    TimeFrequencyPanel timeFrequency;
    std::vector<std::pair<int, int>> trialRows;
    timeFrequency.set_callback([&trialRows](int trial, int row) {
        trialRows.emplace_back(trial, row);
    });
    timeFrequency.form().set_value("rowNumber", 4);
    CHECK(trialRows.size() == 1 && trialRows.back().second == 4 && timeFrequency.row() == 4);
    // The counts of the data shown clamp the choice; select() reports trial and row at once
    timeFrequency.set_counts(10, 3);
    CHECK(trialRows.size() == 2 && trialRows.back() == std::make_pair(0, 2));
    timeFrequency.set_counts(10, 3);
    CHECK(trialRows.size() == 2);
    timeFrequency.select(12, 1);
    CHECK(trialRows.size() == 3 && trialRows.back() == std::make_pair(9, 1) && timeFrequency.trial() == 9);
    timeFrequency.select(9, 1);
    CHECK(trialRows.size() == 3);

    // SPHARA: the system sets labels and limits and reports clamped values
    SPHARAPanel sphara;
    std::vector<std::tuple<std::string, int, int>> options;
    SPHARAPanel::Callbacks spharaCallbacks;
    spharaCallbacks.options_changed = [&options](const std::string& system, int first, int second) {
        options.emplace_back(system, first, second);
    };
    sphara.set_callbacks(std::move(spharaCallbacks));
    sphara.form().set_value("system", std::string("EEG"));
    CHECK(options.size() == 1 && std::get<0>(options.back()) == "EEG" && std::get<1>(options.back()) == 256);
    CHECK(!sphara.form().is_visible("second") && sphara.form().field("first")->label == "EEG");

    // Minimum norm: a fixed method cannot change; the CMNE checkpoint persists
    MinimumNormPanel fixed("dSPM");
    CHECK(fixed.method() == "dSPM" && !fixed.form().is_enabled("method"));
    MinimumNormPanel minimumNorm;
    minimumNorm.set_model_checkpoint("model.onnx");
    MemorySettingsStore store;
    minimumNorm.save(store, "app");
    CHECK(store.values().size() == 1);
    MinimumNormPanel restoredNorm;
    std::vector<std::filesystem::path> checkpoints;
    MinimumNormPanel::Callbacks normCallbacks;
    normCallbacks.model_checkpoint_changed = [&checkpoints](const std::filesystem::path& path) {
        checkpoints.push_back(path);
    };
    restoredNorm.set_callbacks(std::move(normCallbacks));
    restoredNorm.load(store, "app");
    CHECK(restoredNorm.model_checkpoint() == std::filesystem::path("model.onnx") && checkpoints.size() == 1);
}

void test_connectivity_panel()
{
    ConnectivityPanel panel;
    CHECK(panel.metric() == "COR" && panel.number_trials() == 10 && panel.lower_frequency() == 7.0);
    std::vector<std::pair<float, float>> bands;
    std::vector<int> trials;
    ConnectivityPanel::Callbacks callbacks;
    // A host may revert changes while being told about them
    callbacks.number_trials_changed = [&panel, &trials](int value) {
        trials.push_back(value);
        panel.set_number_trials(15);
    };
    callbacks.frequency_band_changed = [&bands](float low, float high) {
        bands.emplace_back(low, high);
    };
    panel.set_callbacks(std::move(callbacks));
    panel.form().set_value("connNrTrials", 40);
    CHECK((trials == std::vector<int>{40}) && panel.number_trials() == 15);
    panel.set_frequency_band(4.0, 8.0);
    CHECK(bands.size() == 2 && bands.back() == std::make_pair(4.0f, 8.0f));

    // Restored settings are not reported
    MemorySettingsStore store;
    panel.form().set_value("connMethod", std::string("PLV"));
    panel.save(store, "app");
    ConnectivityPanel restored;
    std::vector<std::string> metrics;
    ConnectivityPanel::Callbacks restoredCallbacks;
    restoredCallbacks.metric_changed = [&metrics](const std::string& metric) {
        metrics.push_back(metric);
    };
    restored.set_callbacks(std::move(restoredCallbacks));
    restored.load(store, "app");
    CHECK(restored.metric() == "PLV" && restored.number_trials() == 15 && restored.upper_frequency() == 8.0 && metrics.empty());
}

void test_trigger_detection_panel()
{
    mne::Info info;
    for (const char* name : {"MEG 0111", "STI 001", "STI 014"}) {
        mne::ChannelInfo channel;
        channel.ch_name = name;
        channel.kind = std::string(name).starts_with("STI") ? FIFFV_STIM_CH : FIFFV_MEG_CH;
        info.chs.push_back(channel);
    }
    // The old keys: the channel by index, the threshold as mantissa and exponent; colours by trigger type
    MemorySettingsStore store;
    store.set_value("app/TriggerDetectionView/Activated", true);
    store.set_value("app/TriggerDetectionView/ChannelIndex", 1);
    store.set_value("app/TriggerDetectionView/FirstThresholdValue", 2.0);
    store.set_value("app/TriggerDetectionView/SecondThresholdValue", -2);
    store.set_value("app/TriggerDetectionView/ColorTypes", std::string("4"));
    store.set_value("app/TriggerDetectionView/Colors/4", std::string("#00ff00"));
    TriggerDetectionPanel panel;
    std::vector<std::string> channels;
    TriggerDetectionPanel::Callbacks callbacks;
    callbacks.trigger_info_changed = [&channels](const std::map<double, std::string>&, bool, const std::string& channel, double) {
        channels.push_back(channel);
    };
    panel.set_callbacks(std::move(callbacks));
    panel.load(store, "app");
    CHECK(channels.empty() && panel.active() && panel.threshold() == 0.02);
    panel.init(info);
    CHECK((channels == std::vector<std::string>{"STI 014"}) && panel.colors().at(4.0) == "#00ff00");

    // The colour of a detected type shows; another colour is kept for the type
    panel.set_detected_triggers(2, {{2, {{100, 4.0}, {200, 5.0}}}});
    CHECK(panel.form().get<std::string>("triggerColorType") == "4" && panel.form().get<std::string>("triggerColor") == "#00ff00");
    panel.form().set_value("triggerColorType", std::string("5"));
    panel.form().set_value("triggerColor", std::string("#123456"));
    CHECK(panel.colors().at(5.0) == "#123456" && channels.size() == 2);
    MemorySettingsStore saved;
    panel.save(saved, "app");
    CHECK(saved.read_string("app/TriggerDetectionView/ColorTypes", {}) == "4;5" && saved.read_int("app/TriggerDetectionView/ChannelIndex", -1) == 1);
    CHECK(saved.read_string("app/TriggerDetectionView/Colors/5", {}) == "#123456");
}

void test_artifact_and_averaging_panels()
{
    mne::ChannelInfo eog;
    eog.kind = FIFFV_EOG_CH;
    ArtifactPanel artifact({eog});
    std::vector<std::map<std::string, double>> thresholds;
    artifact.set_thresholds_callback([&thresholds](const std::map<std::string, double>& value) {
        thresholds.push_back(value);
    });
    artifact.form().set_value("artifactThresholdsSecond/eog", -4);
    CHECK(thresholds.size() == 1 && thresholds.back().at("eog") == 1e-4 && thresholds.back().at("Active") == 0.0);
    artifact.set_channels({});
    CHECK(thresholds.size() == 2 && thresholds.back().size() == 1 && !artifact.rejection_active());

    // A stored baseline outside the stored epoch window is moved into it, silently
    MemorySettingsStore store;
    store.set_value("app/AveragingSettingsView/preStimSeconds", 50);
    store.set_value("app/AveragingSettingsView/postStimSeconds", 200);
    store.set_value("app/AveragingSettingsView/baselineFromSeconds", -300);
    store.set_value("app/AveragingSettingsView/baselineToSeconds", 500);
    store.set_value("app/AveragingSettingsView/currentStimChannel", std::string("STI 101"));
    AveragingPanel averaging({{"STI 014", 1}, {"STI 101", 2}});
    int reports = 0;
    AveragingPanel::Callbacks callbacks;
    callbacks.baseline_to_changed = [&reports](int) {
        ++reports;
    };
    callbacks.baseline_from_changed = callbacks.baseline_to_changed;
    averaging.set_callbacks(std::move(callbacks));
    averaging.load(store, "app");
    CHECK(averaging.baseline_from() == -50 && averaging.baseline_to() == 0 && reports == 0);
    CHECK(averaging.stim_channel_index() == 2);
    // Shortening the window clamps the baseline and reports it
    averaging.form().set_value("baselineFromSeconds", -40);
    averaging.form().set_value("preStimSeconds", 20);
    CHECK(averaging.baseline_from() == -20 && reports == 2);
}

//=============================================================================================================

void test_filter_design_panel()
{
    FilterDesignPanel panel;
    CHECK(panel.id() == "FilterDesignView" && panel.figure());
    CHECK(panel.from() == 1.0 && panel.to() == 40.0 && panel.taps() == 128 && panel.channel_type() == "All");
    CHECK(panel.filter().filter_type().name() == "BPF" && panel.filter().sampling_frequency() == 600.0);

    std::vector<double> edges;
    int designs = 0;
    std::vector<std::string> types;
    FilterDesignPanel::Callbacks callbacks;
    callbacks.filter_changed = [&designs](const mne::FilterKernel&) {
        ++designs;
    };
    callbacks.from_changed = [&edges](double from) {
        edges.push_back(from);
    };
    callbacks.to_changed = [&edges](double to) {
        edges.push_back(to);
    };
    callbacks.channel_type_changed = [&types](const std::string& type) {
        types.push_back(type);
    };
    panel.set_callbacks(std::move(callbacks));

    // Programmatic setters are silent and clamp to the Nyquist frequency
    panel.set_sampling_rate(200.0);
    panel.set_max_taps(101);
    panel.set_to(150.0);
    panel.set_channel_type("EEG");
    CHECK(designs == 0 && types.empty() && panel.to() == 100.0 && panel.form().field(FilterDesignPanel::taps_key)->maximum == 100.0);
    CHECK(panel.taps() == 100 && panel.filter().filter_order() == 100 && panel.channel_type() == "EEG");

    // User edits design and report; the lower edge stays below the upper one
    panel.form().set_value(FilterDesignPanel::to_key, 30.0);
    CHECK(designs == 1 && (edges == std::vector<double>{1.0, 30.0}) && std::abs(panel.filter().lowpass_freq() - 30.0) < 1e-9);
    CHECK(panel.form().field(FilterDesignPanel::from_key)->maximum == 30.0);
    panel.form().set_value(FilterDesignPanel::channel_type_key, std::string("MEG"));
    CHECK((types == std::vector<std::string>{"MEG"}));

    // A low pass only has an upper edge
    panel.form().set_value(FilterDesignPanel::type_key, std::string("LPF"));
    CHECK(designs == 2 && panel.filter().filter_type().name() == "LPF" && std::abs(panel.filter().lowpass_freq() - 30.0) < 1e-9);
    CHECK(!panel.form().is_visible(FilterDesignPanel::from_key) && panel.form().is_visible(FilterDesignPanel::to_key));
    panel.form().set_value(FilterDesignPanel::type_key, std::string("BPF"));

    // The response figure lays itself out to the view and draws a curve and the filter's name
    FilterResponseFigure& figure = panel.response();
    CHECK(!figure.zoomable() && !figure.plot().magnitude_db().empty() && figure.plot().nyquist() == 100.0);
    figure.resize(320.0, 200.0);
    CHECK(figure.bounds().width == 320.0 && figure.bounds().height == 200.0);
    Canvas canvas(320.0, 200.0);
    figure.draw(canvas, ApproximateTextMetrics(), Font{});
    bool curve = false;
    bool title = false;
    for (const Command& command : canvas.display_list().commands) {
        if (const auto* path = std::get_if<PathShape>(&command.shape)) {
            curve = curve || path->points.size() > 10;
        } else if (const auto* text = std::get_if<TextShape>(&command.shape)) {
            title = title || text->text == panel.filter().name();
        }
    }
    CHECK(curve && title);

    // Coefficients round-trip through a file, and the plot exports as SVG and PNG
    const std::filesystem::path dir = std::filesystem::current_path() / "test_viz_settings_form_filter";
    std::filesystem::create_directories(dir);
    CHECK(panel.export_coefficients(dir / "designed.txt").has_value());
    CHECK(panel.export_plot(dir / "plot.svg").has_value() && std::filesystem::file_size(dir / "plot.svg") > 0);
    CHECK(panel.export_plot(dir / "plot.PNG", 200.0, 120.0).has_value() && std::filesystem::file_size(dir / "plot.PNG") > 0);
    panel.form().set_value(FilterDesignPanel::from_key, 5.0);
    const int before = designs;
    panel.form().set_value(FilterDesignPanel::load_filter_key, (dir / "designed.txt").string());
    CHECK(designs == before + 1 && std::abs(panel.from() - 1.0) < 1e-6 && std::abs(panel.to() - 30.0) < 1e-6);
    CHECK(!panel.load_filter(dir / "missing.txt").has_value());
    std::filesystem::remove_all(dir);

    // Settings keep the keys of the Qt view, the design method as its index, and restore silently
    MemorySettingsStore store;
    panel.form().set_value(FilterDesignPanel::method_key, std::string("Tschebyscheff"));
    panel.save(store, "app");
    CHECK(store.value("app/FilterDesignView/filterDesignMethod") == SettingValue(1));
    CHECK(store.value("app/FilterDesignView/filterTo") == SettingValue(30.0));
    CHECK(!store.contains("app/FilterDesignView/exportFilter"));
    FilterDesignPanel restored;
    int restoredDesigns = 0;
    FilterDesignPanel::Callbacks restoredCallbacks;
    restoredCallbacks.filter_changed = [&restoredDesigns](const mne::FilterKernel&) {
        ++restoredDesigns;
    };
    restored.set_callbacks(std::move(restoredCallbacks));
    restored.load(store, "app");
    CHECK(restoredDesigns == 0 && restored.to() == 30.0 && restored.channel_type() == "MEG");
    CHECK(restored.filter().design_method().name() == "Tschebyscheff");
}

//=============================================================================================================

void test_filter_settings_panel()
{
    FilterSettingsPanel panel;
    CHECK(panel.id() == "FilterSettingsView" && !panel.active() && panel.design());
    FilterDesignPanel& design = *panel.design();
    CHECK(panel.form().get<double>(FilterSettingsPanel::from_key) == design.from());

    bool activated = false;
    int requests = 0;
    FilterSettingsPanel::Callbacks callbacks;
    callbacks.activation_changed = [&activated](bool on) {
        activated = on;
    };
    callbacks.show_design = [&requests]() {
        ++requests;
    };
    panel.set_callbacks(std::move(callbacks));
    int designs = 0;
    std::vector<std::string> types;
    FilterDesignPanel::Callbacks designCallbacks;
    designCallbacks.filter_changed = [&designs](const mne::FilterKernel&) {
        ++designs;
    };
    designCallbacks.channel_type_changed = [&types](const std::string& type) {
        types.push_back(type);
    };
    design.set_callbacks(std::move(designCallbacks));

    panel.set_sampling_rate(500.0);
    CHECK(designs == 0 && panel.form().field(FilterSettingsPanel::to_key)->maximum == 250.0);

    // Edits here are edits of the design, which reports them
    panel.form().set_value(FilterSettingsPanel::to_key, 70.0);
    panel.form().set_value(FilterSettingsPanel::from_key, 3.0);
    CHECK(designs == 2 && design.from() == 3.0 && design.to() == 70.0);
    panel.form().set_value(FilterSettingsPanel::channel_type_key, std::string("EOG"));
    CHECK((types == std::vector<std::string>{"EOG"}) && design.channel_type() == "EOG");

    // Edits of the design show here
    design.form().set_value(FilterDesignPanel::to_key, 60.0);
    design.set_from(8.0);
    CHECK(panel.form().get<double>(FilterSettingsPanel::to_key) == 60.0 && panel.form().get<double>(FilterSettingsPanel::from_key) == 8.0);

    panel.form().set_value(FilterSettingsPanel::active_key, true);
    panel.form().trigger(FilterSettingsPanel::show_design_key);
    CHECK(activated && panel.active() && requests == 1);

    // The clinical mode hides the design action
    CHECK(panel.form().is_visible(FilterSettingsPanel::show_design_key));
    panel.set_gui_mode(Panel::GuiMode::Clinical);
    CHECK(!panel.form().is_visible(FilterSettingsPanel::show_design_key));

    // Settings include the design's and restore silently
    MemorySettingsStore store;
    panel.save(store, "app");
    CHECK(store.value("app/FilterSettingsView/filterActivated") == SettingValue(true));
    CHECK(store.value("app/FilterDesignView/filterFrom") == SettingValue(8.0));
    FilterSettingsPanel restored;
    bool reported = false;
    FilterSettingsPanel::Callbacks restoredCallbacks;
    restoredCallbacks.activation_changed = [&reported](bool) {
        reported = true;
    };
    restored.set_callbacks(std::move(restoredCallbacks));
    restored.load(store, "app");
    CHECK(!reported && restored.active() && restored.design()->from() == 8.0 && restored.design()->channel_type() == "EOG");
    CHECK(restored.form().get<double>(FilterSettingsPanel::to_key) == 60.0);
}


void test_hpi_panel()
{
    CHECK((HPIPanel::parse_frequencies("293, 307;none 0 -5 12x 321") == std::vector<int>{293, 307, -1, -1, -1, -1, 321}));
    CHECK(HPIPanel::parse_frequencies(" , ").empty());
    CHECK(HPIPanel::format_frequencies({154, -1, 166}) == "154, none, 166");

    // Stored settings are restored without reports; an unreadable frequency list keeps the current one
    HPIPanel panel;
    std::vector<std::vector<int>> reported;
    HPIPanel::Callbacks callbacks;
    callbacks.coil_frequencies_changed = [&reported](const std::vector<int>& frequencies) {
        reported.push_back(frequencies);
    };
    panel.set_callbacks(std::move(callbacks));
    MemorySettingsStore store;
    store.set_value("app/HpiSettingsView/coilFreqs", std::string("154, 158, 161"));
    store.set_value("app/HpiSettingsView/fittingWindowSize", 500);
    panel.load(store, "app");
    CHECK((panel.coil_frequencies() == std::vector<int>{154, 158, 161}) && panel.fitting_window_size() == 500 && reported.empty());
    CHECK(panel.list("coilResults")->count() == 3 && panel.coil_presets().empty());
    store.set_value("app/HpiSettingsView/coilFreqs", std::string());
    panel.load(store, "app");
    CHECK((panel.coil_frequencies() == std::vector<int>{154, 158, 161}));
    panel.form().set_value("coilFreqs", std::string("1, 2, 3, 4"));
    CHECK(reported.size() == 1 && panel.coil_presets().size() == 3);
    MemorySettingsStore saved;
    panel.save(saved, "app");
    CHECK(saved.read_string("app/HpiSettingsView/coilFreqs", {}) == "1, 2, 3, 4" && !saved.contains("app/HpiSettingsView/moveThreshold"));
}

void test_coregistration_panel()
{
    CoregistrationPanel panel;
    std::vector<std::filesystem::path> stored;
    CoregistrationPanel::Callbacks callbacks;
    callbacks.transformation_stored = [&stored](const std::filesystem::path& file) {
        stored.push_back(file);
    };
    panel.set_callbacks(std::move(callbacks));
    // The same file can be stored twice
    panel.form().set_value("transStoreFile", std::string("a-trans.fif"));
    panel.form().set_value("transStoreFile", std::string("a-trans.fif"));
    CHECK(stored.size() == 2 && panel.form().get<std::string>("transStoreFile").empty());

    // Rotation is kept in Euler order (z, y, x); scaling follows the mode
    panel.set_transformation(Eigen::Vector3f(0.01f, 0.0f, 0.0f), Eigen::Vector3f(0.5f, 0.0f, 0.0f), Eigen::Vector3f(2.0f, 3.0f, 4.0f));
    CHECK(panel.form().get<double>("translationX") > 9.99 && panel.form().get<double>("rotationZ") > 28.6);
    Eigen::Vector3f rotation;
    Eigen::Vector3f translation;
    Eigen::Vector3f scaling;
    panel.transformation(rotation, translation, scaling);
    CHECK(rotation.isApprox(Eigen::Vector3f(0.5f, 0.0f, 0.0f), 1e-3f) && scaling.isApprox(Eigen::Vector3f::Ones()));
    panel.form().set_value("scalingMode", std::string("Uniform"));
    panel.transformation(rotation, translation, scaling);
    CHECK(scaling.isApprox(Eigen::Vector3f::Constant(2.0f)) && panel.form().is_enabled("scaleX") && !panel.form().is_enabled("scaleY"));

    // Picked fiducials step LPA -> nasion -> RPA
    panel.set_fiducial(Eigen::Vector3f(0.001f, 0.002f, 0.003f));
    CHECK(panel.fiducial() == FIFFV_POINT_NASION && panel.form().get<std::string>("fiducialX") == "0.00 mm");
    CHECK(panel.bem().empty() && panel.omit_distance() > 0.0f && panel.max_iterations() == 20);
}

void test_dipole_fit_panel()
{
    CHECK(DipoleFitPanel::measurement_name("sample_audvis-ave.fif") == "sample_audvis");
    CHECK(DipoleFitPanel::measurement_name("..run_raw.fif") == "run");
    CHECK(DipoleFitPanel::measurement_name("noext") == "noext" && DipoleFitPanel::measurement_name("...").empty());

    DipoleFitPanel panel;
    std::vector<std::string> names;
    DipoleFitPanel::Callbacks callbacks;
    callbacks.model_changed = [&names](DipoleFitPanel::Model, const std::string& name) {
        names.push_back(name);
    };
    panel.set_callbacks(std::move(callbacks));
    panel.add_model(DipoleFitPanel::Model::Noise, "cov.fif");
    CHECK(panel.model(DipoleFitPanel::Model::Noise) == "None" && names.empty());
    panel.form().set_value("noise", std::string("cov.fif"));
    CHECK(names.size() == 1 && names.back() == "cov.fif" && panel.fit_name().empty());
    panel.remove_model(DipoleFitPanel::Model::Noise, "cov.fif");
    CHECK(panel.model(DipoleFitPanel::Model::Noise) == "None" && names.size() == 1);
    panel.form().set_value("measurement", std::string("None"));
    CHECK(panel.fit_name().empty());
}

void test_project_panel()
{
    // A data directory that does not exist keeps the given project; without subjects there is none
    ProjectPanel panel("missing-directory", "Project", "Subject", "Rest");
    CHECK(panel.projects().empty() && panel.project() == "Project" && panel.subject().empty());
    const std::string file = panel.current_file_name();
    CHECK(file.starts_with("missing-directory/Project//") && file.ends_with("_Rest_raw.fif"));
    CHECK(panel.recording_time() == 300000 && !panel.recording_timer());
    std::vector<int> times;
    ProjectPanel::Callbacks callbacks;
    callbacks.recording_time_changed = [&times](int milliseconds) {
        times.push_back(milliseconds);
    };
    panel.set_callbacks(std::move(callbacks));
    panel.form().set_value("seconds", 30);
    CHECK((times == std::vector<int>{330000}));
    panel.set_recording_elapsed_time(330000 - 499);
    CHECK(panel.form().get<std::string>("passedTime") == "00:05:30");
    panel.set_recording_elapsed_time(61000);
    CHECK(panel.form().get<std::string>("passedTime") == "00:01:01");
    panel.set_paradigm_visible(false);
    CHECK(!panel.form().is_visible("paradigm") && panel.form().is_visible("fileName"));
    CHECK(!panel.add_subject("New"));
}

void test_store_keys_and_colors()
{
    MemorySettingsStore store;
    store.set_value("a/b", 1);
    store.set_value("a/c", std::string("x"));
    store.set_value("a/d/e", true);
    store.set_value("ab", 2);
    CHECK((store.child_keys("a") == std::vector<std::string>{"b", "c"}));
    CHECK(store.child_keys("a/d") == std::vector<std::string>{"e"});
    CHECK(store.child_keys("z").empty());

    CHECK(parse_setting_color("#0AC81E") == (Color{10, 200, 30, 255}));
    CHECK(parse_setting_color("#0ac81e80") == (Color{10, 200, 30, 128}));
    CHECK(!parse_setting_color("0ac81e") && !parse_setting_color("#0ac81") && !parse_setting_color("#0ac8zz"));
    CHECK(setting_color(Color{10, 200, 30, 255}) == "#0ac81e");
    CHECK(setting_color(Color{10, 200, 30, 128}) == "#0ac81e80");
}

bool near(double a, double b)
{
    return std::abs(a - b) < 1e-6 * std::max(1.0, std::abs(b));
}

void test_scaling_panel()
{
    ScalingPanel panel(std::vector<std::string>{"mag", "grad", "eeg"});
    CHECK(panel.id() == "ScalingView");
    CHECK(panel.form().field("scaleMAG") && panel.form().field("scaleEEG") && !panel.form().field("scaleEOG"));
    CHECK(panel.scale_map().size() == 7 && panel.scale_map().at(FIFFV_EOG_CH) == 1e-6f);
    CHECK(near(panel.form().get<double>("scaleGRAD"), 300.0));
    std::vector<std::map<int, float>> reports;
    panel.set_callback([&reports](const std::map<int, float>& scales) {
        reports.push_back(scales);
    });
    panel.form().set_value("scaleEEG", 50.0);
    CHECK(reports.size() == 1 && reports.back().at(FIFFV_EEG_CH) == static_cast<float>(50.0 * 1e-6));

    // Linked, MAG and GRAD follow each other by the link factor
    panel.set_mag_grad_link(true);
    CHECK(near(panel.form().get<double>("magGradLink"), 1.0) && reports.size() == 1);
    panel.form().set_value("scaleGRAD", 500.0);
    CHECK(near(panel.form().get<double>("scaleMAG"), 5.0) && reports.size() == 2);
    panel.form().set_value("magGradLink", 2.0);
    CHECK(near(panel.form().get<double>("scaleGRAD"), 250.0) && reports.size() == 3);

    // Stored under the keys of ScalingView in SI units, restored without reports
    MemorySettingsStore store;
    panel.save(store, "app");
    CHECK(store.read_double("app/ScalingView/scaleEEG", 0.0) == static_cast<double>(static_cast<float>(50.0 * 1e-6)));
    CHECK(store.contains("app/ScalingView/scaleSTIM") && !store.contains("app/ScalingView/scaleEMG"));
    ScalingPanel restored;
    restored.load(store, "app");
    CHECK(restored.scale_map().at(FIFFV_EEG_CH) == panel.scale_map().at(FIFFV_EEG_CH));
    CHECK(near(restored.form().get<double>("scaleGRAD"), 250.0));

    // A new map rebuilds the fields without a report
    const std::size_t count = reports.size();
    panel.set_scale_map({{FIFFV_EMG_CH, 2e-3f}});
    CHECK(reports.size() == count && !panel.form().field("scaleMAG") && !panel.form().field("scaleEMG"));
    ScalingPanel all;
    all.set_scale_map({{FIFFV_EMG_CH, 2e-3f}});
    CHECK(near(all.form().get<double>("scaleEMG"), 2.0) && !all.form().field("linkMagGrad"));
}

void test_modality_selection_panel()
{
    mne::ChannelInfo grad;
    grad.kind = FIFFV_MEG_CH;
    grad.unit = FIFF_UNIT_T_M;
    mne::ChannelInfo stim;
    stim.kind = FIFFV_STIM_CH;
    ModalitySelectionPanel panel({grad, stim, grad});
    CHECK(panel.id() == "ModalitySelectionView");
    CHECK((panel.channel_modalities() == std::vector<std::string>{"GRAD", "STIM"}));
    CHECK(panel.form().fields().size() == 2 && panel.form().field("modalityGRAD") && !panel.form().field("modalityMAG"));
    std::vector<std::map<std::string, bool>> reports;
    panel.set_callback([&reports](const std::map<std::string, bool>& modalities) {
        reports.push_back(modalities);
    });
    panel.form().set_value("modalitySTIM", false);
    CHECK(reports.size() == 1 && !reports.back().at("STIM") && reports.back().at("MAG"));

    MemorySettingsStore store;
    panel.save(store, "app");
    CHECK(!store.read_bool("app/ModalitySelectionView/modalitySTIM", true) && store.read_bool("app/ModalitySelectionView/modalityEEG", false));
    ModalitySelectionPanel restored({stim});
    restored.load(store, "app");
    CHECK(!restored.modality_map().at("STIM") && !restored.form().get<bool>("modalitySTIM", true));

    panel.set_modality_map({{"grad", false}});
    CHECK(reports.size() == 1 && panel.form().fields().size() == 1 && !panel.form().get<bool>("modalitygrad", true));
}

void test_average_selection_panel()
{
    AverageSelectionPanel panel;
    CHECK(panel.id() == "AverageSelectionView" && panel.form().fields().empty());
    std::vector<std::map<std::string, bool>> activations;
    std::vector<std::map<std::string, Color>> colors;
    AverageSelectionPanel::Callbacks callbacks;
    callbacks.activation_changed = [&activations](const std::map<std::string, bool>& activation) {
        activations.push_back(activation);
    };
    callbacks.colors_changed = [&colors](const std::map<std::string, Color>& c) {
        colors.push_back(c);
    };
    panel.set_callbacks(std::move(callbacks));

    // The form waits until colours and activations name the same averages
    panel.set_average_colors({{"aud", Color{255, 0, 0, 255}}, {"vis", Color{0, 0, 255, 255}}});
    CHECK(panel.form().fields().empty());
    panel.set_average_activation({{"aud", true}, {"vis", false}});
    CHECK(panel.form().fields().size() == 4 && !panel.form().get<bool>("active/vis", true));
    CHECK(panel.form().get<std::string>("color/aud") == "#ff0000" && activations.empty() && colors.empty());

    panel.form().set_value("active/vis", true);
    CHECK(activations.size() == 1 && activations.back().at("vis"));
    panel.form().set_value("color/vis", std::string("#0ac81e"));
    CHECK(colors.size() == 1 && colors.back().at("vis") == (Color{10, 200, 30, 255}));

    // Stored in the groups of AverageSelectionView, restored by listing them
    MemorySettingsStore store;
    panel.save(store, "app");
    CHECK(store.read_string("app/AverageSelectionView/averageColorMap/vis", {}) == "#0ac81e");
    CHECK(store.read_bool("app/AverageSelectionView/averageActivationMap/vis", false));
    AverageSelectionPanel restored;
    restored.load(store, "app");
    CHECK(restored.average_colors() == panel.average_colors() && restored.average_activation() == panel.average_activation());
    CHECK(restored.form().fields().size() == 4);

    // At most ten averages are listed
    std::map<std::string, Color> many;
    std::map<std::string, bool> on;
    for (int i = 0; i < 12; ++i) {
        many[std::to_string(100 + i)] = Color::black();
        on[std::to_string(100 + i)] = true;
    }
    restored.set_average_colors(many);
    restored.set_average_activation(on);
    CHECK(restored.form().fields().size() == 2 * AverageSelectionPanel::kMaxAverages);
}

void test_apply_to_panel()
{
    ApplyToPanel panel;
    CHECK(panel.id() == "ApplyToView");
    const std::vector<std::string> all{"null", "signalview", "butterflyview", "layoutview"};
    CHECK(panel.selected_views() == all);
    panel.form().set_value("layoutView", false);
    CHECK((panel.selected_views() == std::vector<std::string>{"null", "signalview", "butterflyview"}));
    panel.form().trigger("clearSelected");
    CHECK(panel.selected_views() == std::vector<std::string>{"null"});
    panel.form().trigger("selectAll");
    CHECK(panel.selected_views() == all);
    MemorySettingsStore store;
    panel.save(store, "app");
    CHECK(store.values().empty());
}

void test_raw_view_panel()
{
    RawViewPanel panel;
    CHECK(panel.id() == "FiffRawViewSettings");
    CHECK(panel.zoom() == 16.0 && panel.window_size() == 10 && panel.time_spacer() == 1000);
    CHECK(panel.signal_color() == (Color{0, 0, 255, 255}) && panel.background_color() == Color::white() && panel.image_type() == "PNG");
    std::vector<int> spacers;
    std::vector<Color> signals;
    std::vector<std::string> screenshots;
    RawViewPanel::Callbacks callbacks;
    callbacks.time_spacer_changed = [&spacers](int spacer) {
        spacers.push_back(spacer);
    };
    callbacks.signal_color_changed = [&signals](const Color& color) {
        signals.push_back(color);
    };
    callbacks.screenshot_wanted = [&screenshots](const std::string& type) {
        screenshots.push_back(type);
    };
    panel.set_callbacks(std::move(callbacks));
    panel.form().set_value("distanceTimeSpacer", std::string("200"));
    panel.form().set_value("signalColor", std::string("#102030"));
    panel.form().set_value("imageType", std::string("SVG"));
    panel.form().trigger("makeScreenshot");
    CHECK((spacers == std::vector<int>{200}) && signals.size() == 1 && signals.back() == (Color{16, 32, 48, 255}));
    CHECK(screenshots == std::vector<std::string>{"SVG"});

    // Setters and restored settings are not reported; stored settings of FiffRawViewSettings carry over
    panel.set_time_spacer(500);
    panel.set_signal_color(Color::black());
    CHECK(panel.time_spacer() == 500 && spacers.size() == 1 && signals.size() == 1);
    MemorySettingsStore store;
    store.set_value("app/FiffRawViewSettings/distanceTimeSpacer", 100);
    store.set_value("app/FiffRawViewSettings/viewZoomFactor", 24.0);
    panel.load(store, "app");
    CHECK(panel.time_spacer() == 100 && panel.zoom() == 24.0 && spacers.size() == 1);
    panel.save(store, "app");
    CHECK(!store.contains("app/FiffRawViewSettings/imageType") && store.read_string("app/FiffRawViewSettings/signalColor", {}) == "#000000");

    // Controls not asked for are hidden but kept
    RawViewPanel some({"screenshot", "backgroundColor"});
    CHECK(some.form().field("viewZoomFactor")->hidden && !some.form().field("backgroundColor")->hidden);
    CHECK(!some.form().field("makeScreenshot")->hidden && some.form().field("viewZoomFactor")->persistent);
}

void test_control_3d_panel()
{
    Control3DPanel panel;
    CHECK(panel.id() == "Control3DView" && panel.shows_data() && panel.shows_view() && panel.shows_light());
    CHECK(panel.scene_color() == Color::black() && panel.light_color() == Color::white() && panel.light_intensity() == 0.0);
    CHECK(!panel.full_screen() && !panel.rotation() && !panel.coord_axis() && !panel.multi_view());
    CHECK(panel.form().field(Control3DPanel::data_key)->kind == SettingField::Kind::Custom);

    std::vector<Color> scenes;
    std::vector<Color> lights;
    std::vector<double> intensities;
    std::vector<std::string> events;
    Control3DPanel::Callbacks callbacks;
    callbacks.scene_color_changed = [&scenes](const Color& color) {
        scenes.push_back(color);
    };
    callbacks.light_color_changed = [&lights](const Color& color) {
        lights.push_back(color);
    };
    callbacks.light_intensity_changed = [&intensities](double value) {
        intensities.push_back(value);
    };
    callbacks.rotation_changed = [&events](bool on) {
        events.push_back(on ? "rotate" : "still");
    };
    callbacks.screenshot_wanted = [&events]() {
        events.emplace_back("screenshot");
    };
    callbacks.single_view_wanted = [&events]() {
        events.emplace_back("single");
    };
    callbacks.multi_view_wanted = [&events]() {
        events.emplace_back("multi");
    };
    panel.set_callbacks(std::move(callbacks));
    panel.form().set_value("sceneColor", std::string("#102030"));
    panel.form().set_value("lightColor", std::string("#ff8000"));
    panel.form().set_value("lightIntensity", 1.5);
    panel.form().set_value("rotate", true);
    panel.form().set_value("viewMode", std::string("multi"));
    panel.form().set_value("viewMode", std::string("single"));
    panel.form().trigger("takeScreenshot");
    CHECK((scenes == std::vector<Color>{{16, 32, 48, 255}}) && (lights == std::vector<Color>{{255, 128, 0, 255}}));
    CHECK((intensities == std::vector<double>{1.5}));
    CHECK((events == std::vector<std::string>{"rotate", "multi", "single", "screenshot"}));

    // Setters are silent
    panel.set_scene_color(Color::white());
    panel.set_light_intensity(2.0);
    panel.set_rotation(false);
    panel.set_multi_view(true);
    CHECK(panel.scene_color() == Color::white() && panel.light_intensity() == 2.0 && !panel.rotation() && panel.multi_view());
    CHECK(scenes.size() == 1 && intensities.size() == 1 && events.size() == 4);

    // Flags show the parts; the options are not stored, as the hosts do not apply them on start
    panel.set_flags({"View"});
    CHECK(!panel.shows_data() && panel.shows_view() && !panel.shows_light());
    CHECK(!panel.form().is_visible(Control3DPanel::data_key) && panel.form().is_visible("rotate"));
    CHECK(!panel.form().is_visible("lightIntensity") && !panel.form().is_visible("lightColor"));
    CHECK(events.size() == 4);
    MemorySettingsStore store;
    panel.save(store, "app");
    CHECK(store.values().empty());
    store.set_value("app/Control3DView/rotate", true);
    panel.load(store, "app");
    CHECK(!panel.rotation() && events.size() == 4);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

void test_bids_panel()
{
    BIDSPanel panel;
    CHECK(panel.id() == "BidsView" && panel.tree(BIDSPanel::tree_key) == &panel.items());
    SettingsForm& f = panel.form();
    CHECK(f.field("name") && !f.field("name")->persistent && !f.is_enabled("addSession") && !f.is_visible("move"));

    // Without callbacks the panel edits its own tree and selects what it added
    std::vector<int> picked;
    BIDSPanel::Callbacks callbacks;
    callbacks.selection_changed = [&picked](int node) {
        picked.push_back(node);
    };
    panel.set_callbacks(callbacks);
    f.trigger("addSubject");
    CHECK(panel.bids_tree().subjects().empty());
    f.set_value("name", std::string("Alice B"));
    f.trigger("addSubject");
    CHECK(panel.bids_tree().subjects().size() == 1);
    const int alice = panel.bids_tree().subjects().front();
    CHECK(panel.bids_tree().node(alice).name == "sub-AliceB" && panel.selected() == alice && picked == std::vector<int>({alice}));
    CHECK(panel.items().node(alice).text == "sub-AliceB" && f.is_enabled("addSession"));
    f.set_value("name", std::string("pre"));
    f.trigger("addSession");
    const int pre = panel.bids_tree().node(alice).children.front();
    CHECK(panel.bids_tree().node(pre).name == "ses-pre" && panel.selected() == pre && panel.items().node(pre).parent == alice);
    f.set_value("name", std::string("ses-post"));
    f.trigger("rename");
    CHECK(panel.bids_tree().node(pre).name == "ses-post" && panel.items().node(pre).text == "ses-post");

    // A tree of the owner: data move to other sessions, sessions to other subjects
    BIDSTree bids;
    const int s1 = bids.add_subject("01");
    const int ses1 = bids.add_session(s1, "01");
    const BIDSTree::Placement raw = bids.add_data_to_session(ses1, "raw.fif", BIDSTree::Functional);
    bids.add_to_data(raw.item, "average", 20);
    const BIDSTree::Placement t1 = bids.add_data_to_session(ses1, "T1.mgz", BIDSTree::Anatomical);
    const int s2 = bids.add_subject("02");
    const int ses2 = bids.add_session(s2, "02");
    panel.select(-1);
    picked.clear();
    panel.set_bids_tree(bids);
    CHECK(panel.items().count() == 9 && panel.selected() == -1 && !f.is_enabled("remove"));
    panel.select(raw.item);
    CHECK(picked.empty() && f.get<bool>("canMove") && f.is_visible("move") && f.field("target")->label == "Move data to");
    CHECK(f.field("target")->choices == std::vector<SettingChoice>({{std::to_string(ses2), "sub-02/ses-02"}}));
    f.trigger("move");
    const int func2 = panel.bids_tree().node(ses2).children.front();
    CHECK(panel.bids_tree().node(raw.item).parent == func2 && !panel.bids_tree().contains(raw.folder) && panel.selected() == raw.item);
    CHECK(panel.items().node(raw.item).parent == func2 && panel.items().children(raw.item).size() == 1);

    // Folders and sub-items do not move
    panel.select(func2);
    CHECK(!f.get<bool>("canMove") && f.is_enabled("remove"));

    // With callbacks the owner edits; the panel keeps its tree until handed a new one
    std::vector<std::pair<int, int>> sessionMoves;
    std::vector<int> removed;
    std::vector<std::string> subjects;
    callbacks.move_session = [&sessionMoves](int session, int subject) {
        sessionMoves.emplace_back(session, subject);
    };
    callbacks.remove = [&removed](int node) {
        removed.push_back(node);
    };
    callbacks.add_subject = [&subjects](const std::string& name) {
        subjects.push_back(name);
    };
    panel.set_callbacks(callbacks);
    panel.select(ses1);
    CHECK(f.field("target")->choices == std::vector<SettingChoice>({{std::to_string(s2), "sub-02"}}));
    f.trigger("move");
    CHECK((sessionMoves == std::vector<std::pair<int, int>>({{ses1, s2}})) && panel.bids_tree().node(ses1).parent == s1);
    f.trigger("addSubject");
    CHECK(subjects == std::vector<std::string>({"ses-post"}) && panel.bids_tree().subjects().size() == 2);
    f.trigger("remove");
    CHECK(removed == std::vector<int>({ses1}));
    // Delete in the tree removes all but subjects
    CHECK(panel.items().request_remove() && removed.size() == 2);
    panel.select(s1);
    CHECK(!panel.items().request_remove() && removed.size() == 2);

    // A new tree keeps collapsed nodes collapsed and expands new ones; a vanished selection is cleared silently
    panel.items().set_expanded(ses1, false);
    const int t1Item = t1.item;
    bids.move_data(t1Item, ses2);
    bids.remove(s1);
    const int s3 = bids.add_subject("03");
    const int ses3 = bids.add_session(s3, "03");
    picked.clear();
    panel.set_bids_tree(bids);
    CHECK(panel.selected() == -1 && picked.empty() && !panel.items().contains(ses1));
    CHECK(panel.items().is_expanded(s3) && panel.items().is_expanded(ses2) && panel.items().contains(ses3));
    bids.rename(s3, "sub-03b");
    panel.items().set_expanded(s3, false);
    panel.set_bids_tree(bids);
    CHECK(!panel.items().is_expanded(s3) && panel.items().node(s3).text == "sub-03b");
}

int main()
{
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"fields_and_values", test_fields_and_values},
        {"conditions", test_conditions},
        {"flags", test_flags},
        {"listeners", test_listeners},
        {"info_paths_colors_and_removal", test_info_paths_colors_and_removal},
        {"compensator_panel", test_compensator_panel},
        {"projectors_panel", test_projectors_panel},
        {"forward_panel", test_forward_panel},
        {"processing_panels", test_processing_panels},
        {"connectivity_panel", test_connectivity_panel},
        {"trigger_detection_panel", test_trigger_detection_panel},
        {"artifact_and_averaging_panels", test_artifact_and_averaging_panels},
        {"filter_design_panel", test_filter_design_panel},
        {"filter_settings_panel", test_filter_settings_panel},
        {"hpi_panel", test_hpi_panel},
        {"coregistration_panel", test_coregistration_panel},
        {"dipole_fit_panel", test_dipole_fit_panel},
        {"project_panel", test_project_panel},
        {"store_keys_and_colors", test_store_keys_and_colors},
        {"scaling_panel", test_scaling_panel},
        {"modality_selection_panel", test_modality_selection_panel},
        {"average_selection_panel", test_average_selection_panel},
        {"apply_to_panel", test_apply_to_panel},
        {"raw_view_panel", test_raw_view_panel},
        {"control_3d_panel", test_control_3d_panel},
        {"bids_panel", test_bids_panel},
    };
    for (const auto& [name, test] : tests) {
        const int before = g_failures;
        test();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", name);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
