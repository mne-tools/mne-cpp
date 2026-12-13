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
#include <mne/base/temporary_directory.h>
#include <mne/viz/host/settings_store.h>
#include <mne/viz/panels/compensator_panel.h>
#include <mne/viz/panels/connectivity_panel.h>
#include <mne/viz/panels/panel.h>
#include <mne/viz/panels/projectors_panel.h>
#include <mne/viz/panels/time_frequency_panel.h>
#include <mne/core/compensation.h>
#include <mne/core/projection.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <utility>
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

    // Choices that leave none drop the value; a value no choice has falls back to the first
    form.add_choice("kind", "Kind", {{"a", "A"}, {"b", "B"}}, "b");
    form.set_choices("kind", {{"c", "C"}});
    CHECK(form.get<std::string>("kind") == "c");
    form.set_choices("kind", {});
    CHECK(!form.value("kind") && form.get<std::string>("kind", "none") == "none");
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

void test_time_frequency_panel()
{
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

    // The panel as hosts see it: its id, title, width and form
    CHECK(panel.id() == "ConnectivitySettingsView" && panel.title() == "Connectivity Settings" && panel.width() == 330);
    CHECK(panel.shared_form().get() == &panel.form());

    // Trigger types of the data join the choices once; the window and the trigger are reported
    panel.set_trigger_types({"1", "2"});
    panel.set_trigger_types({"2", "3"});
    const SettingsForm& form = panel.form();
    CHECK((form.field("connTriggerType")->choices == std::vector<SettingChoice>({{"1", "1"}, {"2", "2"}, {"3", "3"}})));
    std::vector<std::string> windows;
    std::vector<std::string> triggers;
    ConnectivityPanel::Callbacks reported;
    reported.window_type_changed = [&windows](const std::string& window) {
        windows.push_back(window);
    };
    reported.trigger_type_changed = [&triggers](const std::string& trigger) {
        triggers.push_back(trigger);
    };
    std::vector<std::string> methods;
    reported.metric_changed = [&methods](const std::string& metric) {
        methods.push_back(metric);
    };
    panel.set_callbacks(std::move(reported));
    panel.form().set_value("connWindowType", std::string("Ones"));
    panel.form().set_value("connTriggerType", std::string("2"));
    panel.form().set_value("connMethod", std::string("COH"));
    panel.form().set_value("connFreqLow", 5.0);
    CHECK((windows == std::vector<std::string>{"Ones"}) && panel.window_type() == "Ones");
    CHECK((triggers == std::vector<std::string>{"2"}) && panel.trigger_type() == "2" && panel.metric() == "COH");
    CHECK((methods == std::vector<std::string>{"COH"}));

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

/** A panel of its own fields, for what Panel does with any of them. */
class SamplePanel : public Panel
{
public:
    SamplePanel()
    : Panel("SampleView", "Sample")
    {
        form().add_bool("shown", "Shown", false);
        form().add_text("note", "Note", "");
        SettingField scratch;
        scratch.key = "scratch";
        scratch.kind = SettingField::Kind::Text;
        scratch.label = "Scratch";
        scratch.default_value = std::string();
        scratch.persistent = false;
        form().add(std::move(scratch));
    }
};

void test_panel_load_and_save()
{
    // Flags and texts survive a store, even as the text a store may hand back; fields that are not kept stay
    SamplePanel panel;
    panel.form().set_value("shown", true);
    panel.form().set_value("note", std::string("left"));
    panel.form().set_value("scratch", std::string("draft"));
    MemorySettingsStore store;
    panel.save(store, "app");
    CHECK(store.contains("app/SampleView/shown") && store.contains("app/SampleView/note") && !store.contains("app/SampleView/scratch"));
    store.set_value("app/SampleView/scratch", std::string("stale"));
    SamplePanel restored;
    restored.load(store, "app");
    CHECK(restored.form().get<bool>("shown") && restored.form().get<std::string>("note") == "left");
    CHECK(restored.form().get<std::string>("scratch").empty());
    store.set_value("app/SampleView/shown", std::string("false"));
    restored.load(store, "app");
    CHECK(!restored.form().get<bool>("shown"));
    restored.load(store, "");
    CHECK(restored.form().get<std::string>("note") == "left");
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

void test_file_settings_store()
{
    const mne::TemporaryDirectory dir("test_viz_settings_form");
    const std::filesystem::path file = dir.file_path("nested/settings.json");
    {
        FileSettingsStore missing(file); // no file yet: empty, and saving makes the directory
        CHECK(missing.values().empty() && missing.path() == file);
        missing.set_value("app/flag", true);
        missing.set_value("app/count", 42);
        missing.set_value("app/gain", 0.25);
        missing.set_value("app/name", std::string("Fz \"left\" µV"));
        CHECK(missing.save() && std::filesystem::exists(file));
    }
    // Values survive a restart with their types
    FileSettingsStore reread(file);
    CHECK(reread.values().size() == 4);
    CHECK(reread.value("app/flag") == std::optional<SettingValue>(true));
    CHECK(reread.value("app/count") == std::optional<SettingValue>(42));
    CHECK(reread.value("app/gain") == std::optional<SettingValue>(0.25));
    CHECK(reread.value("app/name") == std::optional<SettingValue>(std::string("Fz \"left\" µV")));
    CHECK((reread.child_keys("app") == std::vector<std::string>{"count", "flag", "gain", "name"}));

    // A file that is not JSON starts empty
    std::ofstream(dir.file_path("broken.json")) << "not json";
    CHECK(FileSettingsStore(dir.file_path("broken.json")).values().empty());
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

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
        {"time_frequency_panel", test_time_frequency_panel},
        {"connectivity_panel", test_connectivity_panel},
        {"panel_load_and_save", test_panel_load_and_save},
        {"store_keys_and_colors", test_store_keys_and_colors},
        {"file_settings_store", test_file_settings_store},
    };
    for (const auto& [name, test] : tests) {
        const int before = g_failures;
        test();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", name);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
