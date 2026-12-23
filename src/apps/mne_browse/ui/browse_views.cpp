//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_views.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The views of MNE Browse.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "browse_views.h"
#include "browse_filter_step.h"

#include <mne/core/core.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <set>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The type of channel @p k as mne.channel_type names it; "misc" for an unknown kind. */
std::string type_of(const Info& info, int k)
{
    try {
        return info.channel_type(k);
    } catch (const std::invalid_argument&) {
        return "misc";
    }
}

/** @return The trace colour of a channel type in @p theme. */
Color trace_color(const Theme& theme, const std::string& type)
{
    if (type == "grad") {
        return theme.trace_color(Theme::TraceType::MEGGradiometer);
    }
    if (type == "mag") {
        return theme.trace_color(Theme::TraceType::MEGMagnetometer);
    }
    if (type == "eeg") {
        return theme.trace_color(Theme::TraceType::EEG);
    }
    if (type == "eog") {
        return theme.trace_color(Theme::TraceType::EOG);
    }
    if (type == "ecg") {
        return theme.trace_color(Theme::TraceType::ECG);
    }
    if (type == "emg") {
        return theme.trace_color(Theme::TraceType::EMG);
    }
    if (type == "stim") {
        return theme.trace_color(Theme::TraceType::Stimulus);
    }
    return theme.trace_color(Theme::TraceType::Misc);
}

/** @return The scale-map key of a channel of an evoked response: the unit of MEG, the kind otherwise. */
int evoked_scale_key(const ChannelInfo& ch)
{
    return ch.kind == FIFFV_MEG_CH ? ch.unit : ch.kind;
}

/** @return Whether channel @p ch is of @p type ("grad", "mag" or "eeg"). */
bool of_type(const ChannelInfo& ch, const std::string& type)
{
    if (type == "eeg") {
        return ch.kind == FIFFV_EEG_CH;
    }
    return ch.kind == FIFFV_MEG_CH && (type == "grad" ? ch.unit == FIFF_UNIT_T_M : ch.unit == FIFF_UNIT_T);
}

/** @return The top of the plots of @p type: a little above the largest value of its good channels, as MNE-Python's evoked plots. */
std::map<int, float> evoked_scales(const std::vector<BrowseAverage>& averages, const std::string& type, double quantile = 1.0)
{
    std::map<int, float> scales{{FIFF_UNIT_T_M, 2.0e-10f}, {FIFF_UNIT_T, 5.0e-12f}, {FIFFV_EEG_CH, 1.5e-5f}, {FIFFV_EOG_CH, 1.5e-4f}};
    std::vector<double> peaks;
    int key = 0;
    for (const BrowseAverage& average : averages) {
        const Info& info = average.evoked.info;
        for (std::size_t row = 0; row < info.chs.size() && static_cast<Eigen::Index>(row) < average.evoked.data.rows(); ++row) {
            const ChannelInfo& ch = info.chs[row];
            if (!of_type(ch, type) || info.isBad(ch.ch_name)) {
                continue;
            }
            key = evoked_scale_key(ch);
            peaks.push_back(average.evoked.data.row(static_cast<Eigen::Index>(row)).cwiseAbs().maxCoeff());
        }
    }
    if (!peaks.empty() && key != 0) {
        // The quantile of the peaks of the channels: 1 for the largest, less to let most channels fill their boxes
        const auto k = static_cast<std::size_t>(std::lround(std::clamp(quantile, 0.0, 1.0) * static_cast<double>(peaks.size() - 1)));
        std::ranges::nth_element(peaks, peaks.begin() + static_cast<std::ptrdiff_t>(k));
        if (peaks[k] > 0.0) {
            scales[key] = static_cast<float>(peaks[k] * 1.1);
        }
    }
    return scales;
}

/** @return The name of a channel type in titles. */
std::string type_title(const std::string& type)
{
    return type == "grad" ? "Gradiometers" : (type == "mag" ? "Magnetometers" : (type == "eeg" ? "EEG" : type));
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Color mne::browse_event_color(int id, const Theme& theme)
{
    static constexpr std::array<Color, 8> kLight{Color{0, 114, 178}, Color{213, 94, 0}, Color{0, 158, 115}, Color{204, 121, 167},
                                                 Color{230, 159, 0}, Color{86, 180, 233}, Color{120, 94, 240}, Color{110, 110, 110}};
    static constexpr std::array<Color, 8> kDark{Color{86, 180, 233}, Color{240, 140, 70}, Color{60, 200, 150}, Color{224, 150, 190},
                                                Color{240, 190, 60}, Color{140, 210, 245}, Color{170, 150, 250}, Color{170, 170, 170}};
    const auto index = static_cast<std::size_t>((id > 0 ? id - 1 : -id) % 8);
    return theme.is_dark ? kDark.at(index) : kLight.at(index);
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrowseTraces::BrowseTraces(BrowseSession& session, BrowseRunner run, BrowsePoster post)
: m_session(session)
, m_run(std::move(run))
, m_theme(Theme::light(ThemeAccent::Green))
, m_buffer(std::make_unique<TraceBuffer>())
, m_browser(std::make_unique<TraceBrowserClient>())
{
    m_browser->set_source(m_buffer.get());
    m_browser->set_window_seconds(10.0);
    TraceBrowserClient::Callbacks callbacks;
    callbacks.channel_bad_toggled = [this](int channel, bool bad) {
        if (channel >= 0 && channel < m_session.info().nchan) {
            m_run("browse.bads.set", JSONObject{{"channel", m_session.info().ch_names[static_cast<std::size_t>(channel)]}, {"bad", bad}});
        }
    };
    callbacks.scroll_changed = [this](int sample) {
        // While a drag or a glide scrolls, the traces follow on their own; the session hears of where they came to rest
        if (!m_applying && m_session.is_open() && m_browser->scrolling()) {
            show_samples(sample, m_browser->visible_sample_count(), false);
        }
    };
    callbacks.scroll_settled = [this](int sample) {
        if (m_applying || !m_session.is_open()) {
            return;
        }
        // The person's scroll waits for no samples: they are drawn as they arrive
        m_settling = true;
        m_run("browse.view", JSONObject{{"start", (sample - m_session.first_sample()) / m_session.sfreq()}, {"duration", m_session.view().duration}});
        m_settling = false;
    };
    callbacks.zoom_changed = [this](double) {
        if (m_applying || !m_session.is_open()) {
            return;
        }
        const double duration = m_browser->visible_sample_count() / m_session.sfreq();
        if (duration > 0.0 && std::abs(duration - m_session.view().duration) > 1e-3) {
            m_run("browse.view", JSONObject{{"start", (m_browser->first_visible_sample() - m_session.first_sample()) / m_session.sfreq()}, {"duration", duration}});
        }
    };
    callbacks.range_selected = [this](int first, int last) {
        if (!m_session.is_open() || last <= first) {
            return;
        }
        m_run("browse.annotations.add",
              JSONObject{{"onset", (first - m_session.first_sample()) / m_session.sfreq()}, {"duration", (last - first + 1) / m_session.sfreq()}, {"description", "BAD_"}});
    };
    // The tools of the palette
    const auto seconds = [this](int sample) {
        return (sample - m_session.first_sample()) / m_session.sfreq();
    };
    callbacks.view_requested = [this, seconds](int first, int count) {
        if (m_session.is_open() && count > 0) {
            m_run("browse.view", JSONObject{{"start", std::max(0.0, seconds(first))}, {"duration", std::clamp(count / m_session.sfreq(), 0.1, 600.0)}});
        }
    };
    callbacks.amplitude_zoom_requested = [this](double factor) {
        if (!m_session.is_open() || factor <= 0.0) {
            return;
        }
        // The scale is the amplitude at the edge of a lane: a larger trace is a smaller scale, the same for every type
        const std::map<std::string, double> current = m_session.view().scales.empty() ? browse_default_scales() : m_session.view().scales;
        JSONObject scales;
        for (const auto& [type, scale] : current) {
            scales.insert(type, scale / factor);
        }
        m_run("browse.scales", scales);
    };
    callbacks.tool_span_drawn = [this, seconds](const std::string& tool, int first, int last, int row) {
        if (!m_session.is_open() || last <= first) {
            return;
        }
        if (tool == viz::trace_tool::probe) {
            if (m_analyse) {
                m_analyse("spectrum", first, last, row);
            }
            return;
        }
        std::string description = "BAD_";
        if (m_tools != nullptr && tool == viz::trace_tool::annotate) {
            if (const SettingsForm* options = m_tools->options(tool)) {
                description = annotation_description(*options);
                const std::string hex = options->get<std::string>("color");
                if (hex.size() == 7 && hex[0] == '#') {
                    m_annotationColors[description] = Color{static_cast<std::uint8_t>(std::stoi(hex.substr(1, 2), nullptr, 16)),
                                                            static_cast<std::uint8_t>(std::stoi(hex.substr(3, 2), nullptr, 16)),
                                                            static_cast<std::uint8_t>(std::stoi(hex.substr(5, 2), nullptr, 16))};
                }
            }
        } else if (m_tools != nullptr && tool == viz::trace_tool::bad) {
            if (const SettingsForm* options = m_tools->options(tool)) {
                description = options->get<std::string>("label");
            }
        }
        m_run("browse.annotations.add", JSONObject{{"onset", seconds(first)}, {"duration", (last - first + 1) / m_session.sfreq()}, {"description", description}});
    };
    callbacks.tool_clicked = [this](const std::string& tool, int sample, int row) {
        if (!m_session.is_open()) {
            return;
        }
        if (tool == viz::trace_tool::event) {
            const SettingsForm* options = m_tools != nullptr ? m_tools->options(tool) : nullptr;
            m_run("browse.events.add", JSONObject{{"sample", sample}, {"id", options != nullptr ? options->get<int>("id", 1) : 1}});
        } else if (tool == viz::trace_tool::probe && m_analyse) {
            m_analyse("topomap", sample, sample, row);
        }
    };
    callbacks.event_moved = [this, seconds](int index, int sample) {
        if (m_session.is_open() && index >= 0 && index < m_session.events().rows()) {
            m_run("browse.events.edit", JSONObject{{"index", index}, {"time", std::max(0.0, seconds(sample))}});
        }
    };
    callbacks.tool_deleted = [this](const std::string& tool, int index) {
        if (!m_session.is_open() || index < 0) {
            return;
        }
        m_run(tool == viz::trace_tool::event ? "browse.events.remove" : "browse.annotations.remove", JSONObject{{"index", index}});
    };
    m_browser->set_callbacks(std::move(callbacks));
    m_browser->set_annotation_selection_enabled(true);
    m_post = std::move(post);
    // The samples around the view, computed ahead on the cache's thread; their arrival reaches the window's thread
    m_cache = std::make_unique<BrowseSampleCache>(BrowseSampleCache::default_max_bytes, [poster = m_post, alive = std::weak_ptr<bool>(m_alive), this]() {
        if (poster) {
            poster([alive, this]() {
                if (!alive.expired() && m_session.is_open()) {
                    show_samples(m_browser->first_visible_sample(), m_browser->visible_sample_count(), false);
                }
            });
        }
    });
}

//=============================================================================================================

BrowseTraces::~BrowseTraces()
{
    // The threads post to the window: they end before it goes
    m_alive.reset();
    m_cache.reset();
    join_finished(true);
}

//=============================================================================================================

void BrowseTraces::set_tools(ToolRegistry* tools, std::function<void(const std::string& what, int first, int last, int row)> analyse)
{
    m_tools = tools;
    m_analyse = std::move(analyse);
}

//=============================================================================================================

void BrowseTraces::set_theme(const Theme& theme)
{
    m_theme = theme;
    m_browser->set_background_color(theme.surface);
    TraceBrowserClient::Colors colors;
    colors.ruler_time = theme.surface_sunken;
    colors.ruler_stim = theme.surface_sunken;
    colors.label_background = theme.surface_sunken;
    colors.overview_background = theme.surface_sunken;
    colors.overview_text = with_alpha(theme.muted_text, 200);
    colors.overview_empty_text = theme.subtle_text;
    colors.track = theme.surface_sunken;
    colors.thumb = theme.border_strong;
    colors.thumb_pressed = theme.muted_text;
    colors.rule = theme.border;
    colors.edge = theme.border;
    colors.divider = theme.separator;
    colors.track_edge = theme.border;
    colors.text = theme.text;
    colors.header_text = theme.muted_text;
    colors.stim_text = theme.muted_text;
    colors.muted_text = theme.muted_text;
    colors.subtle_text = theme.subtle_text;
    colors.tick_major = theme.muted_text;
    colors.tick_minor = theme.border_strong;
    colors.tick_label = theme.muted_text;
    colors.level_track = theme.border;
    colors.selection = with_alpha(theme.accent_subtle, 200);
    colors.button = theme.surface_sunken;
    colors.button_active = theme.accent_subtle;
    colors.button_pressed = theme.pressed;
    colors.button_edge = theme.border;
    colors.button_text = theme.text;
    m_browser->set_colors(colors);
    reload_channels();
    apply_markers();
}

//=============================================================================================================

void BrowseTraces::update(BrowseSession::Change change)
{
    switch (change) {
        case BrowseSession::Change::Recording:
            m_loadedFirst = 0;
            m_loadedLast = -1;
            if (!m_session.is_open()) {
                reload_overview();
                m_cache->set_input({});
                m_buffer->clear_data();
                m_buffer->set_channels({});
                m_browser->data_changed();
                return;
            }
            m_browser->set_sfreq(m_session.sfreq());
            m_browser->set_file_bounds(m_session.first_sample(), m_session.last_sample());
            reload_channels();
            reload_data(true);
            reload_overview();
            apply_view();
            apply_markers();
            break;
        case BrowseSession::Change::Bads:
            reload_channels();
            reload_data(true);
            reload_overview();
            break;
        case BrowseSession::Change::Filter:
        case BrowseSession::Change::Projectors:
            reload_data(true);
            reload_overview();
            break;
        case BrowseSession::Change::Events:
        case BrowseSession::Change::Annotations:
            apply_markers();
            break;
        case BrowseSession::Change::View:
            apply_view();
            reload_data(false);
            break;
        case BrowseSession::Change::Averages:
        case BrowseSession::Change::Covariance:
            break;
    }
}

//=============================================================================================================

std::map<int, float> BrowseTraces::scale_map() const
{
    std::map<int, float> scales = RawTraceBuffer::default_scale_map();
    const std::map<std::string, int> keys{{"grad", RawTraceBuffer::meg_grad_scale_key}, {"mag", RawTraceBuffer::meg_mag_scale_key}, {"eeg", FIFFV_EEG_CH}, {"eog", FIFFV_EOG_CH}, {"ecg", FIFFV_ECG_CH}, {"emg", FIFFV_EMG_CH}, {"stim", FIFFV_STIM_CH}, {"misc", FIFFV_MISC_CH}};
    for (const auto& [type, value] : m_session.view().scales) {
        if (const auto key = keys.find(type); key != keys.end()) {
            scales[key->second] = static_cast<float>(value * browse_display_unit(type));
        }
    }
    return scales;
}

//=============================================================================================================

void BrowseTraces::reload_channels()
{
    if (!m_session.is_open()) {
        return;
    }
    const Info& info = m_session.info();
    std::vector<TraceBuffer::ChannelSpec> specs = RawTraceBuffer::channel_specs(info);
    for (std::size_t k = 0; k < specs.size(); ++k) {
        specs[k].color = trace_color(m_theme, type_of(info, static_cast<int>(k)));
        specs[k].bad = info.isBad(info.ch_names[k]);
    }
    m_buffer->set_sample_rate(static_cast<float>(m_session.sfreq()));
    m_buffer->set_scale_map(scale_map());
    m_buffer->set_channels(std::move(specs));
    m_browser->data_changed();
}

//=============================================================================================================

void BrowseTraces::reload_data(bool force)
{
    if (!m_session.is_open()) {
        return;
    }
    if (force) {
        // The samples are computed otherwise now: the cache forgets those of before
        m_deferSamples = m_post && m_session.filter().applies() && !browse_filter_warning(m_session.filter(), m_session.sfreq(), m_session.samples()).empty();
        if (m_deferSamples) {
            // Never present the previous filter's traces as the new result while the cache works.
            m_buffer->clear_data();
            m_browser->data_changed();
        }
        m_cache->set_input(m_session.trace_input());
        m_loadedFirst = 0;
        m_loadedLast = -1;
    }
    const BrowseView& view = m_session.view();
    const double sfreq = m_session.sfreq();
    const int first = m_session.first_sample() + static_cast<int>(std::lround(view.start * sfreq));
    // A command finds the samples of its window there when it returns; the person's scroll waits for none
    show_samples(first, std::max(1, static_cast<int>(std::lround(view.duration * sfreq))), !m_settling);
}

//=============================================================================================================

void BrowseTraces::show_samples(int first, int span, bool now)
{
    span = std::max(span, 1);
    const int last = first + span - 1;
    const int direction = first > m_shownFirst ? 1 : (first < m_shownFirst ? -1 : m_direction);
    m_shownFirst = first;
    m_direction = direction;
    m_cache->set_view(first, span, direction);
    if (first >= m_loadedFirst && std::min(last, m_session.last_sample()) <= m_loadedLast) {
        return;
    }
    if ((now && !m_deferSamples) || !m_post) {
        m_cache->compute_now(first, last);
    }
    // Half a window on either side, as far as the cache holds them: copied, not computed
    const int from = std::max(m_session.first_sample(), first - span / 2);
    const int to = std::min(m_session.last_sample(), last + span / 2);
    const auto [heldFirst, heldLast] = m_cache->held_range(first, from, to);
    if (heldLast < heldFirst || (heldFirst == m_loadedFirst && heldLast == m_loadedLast)) {
        return;
    }
    std::vector<std::vector<float>> rows = m_cache->copy(heldFirst, heldLast);
    if (rows.empty()) {
        return;
    }
    m_loadedFirst = heldFirst;
    m_loadedLast = heldLast;
    m_buffer->set_rows(std::move(rows), heldFirst);
    m_browser->data_changed();
}

//=============================================================================================================

void BrowseTraces::reload_overview()
{
    // The overview bar shows the whole recording as the traces show it, not only the samples of the buffer
    join_finished(false);
    BrowseTraceInput input = m_session.trace_input();
    if (input.key.empty()) {
        m_overviewKey.clear();
        m_overviewShown.clear();
        m_browser->set_overview(nullptr);
        return;
    }
    if (input.key == m_overviewKey) {
        return;
    }
    m_overviewKey = input.key;
    // Another recording forgets the overview of the last one at once; a new filter or projector shows the last
    // overview of the recording until the new one is there
    const std::string file = utf8_from_path(m_session.file());
    if (file != m_overviewFile) {
        m_overviewFile = file;
        m_browser->set_overview(nullptr);
    }
    if (!m_post) {
        show_overview(m_session.overview());
        m_overviewShown = m_overviewKey;
        return;
    }
    for (Task& task : m_overviewTasks) {
        task.cancel->store(true);
    }
    Task task;
    task.thread = std::thread([source = std::move(input), cancel = task.cancel, done = task.done, post = m_post, alive = std::weak_ptr<bool>(m_alive), this]() mutable {
        std::optional<BrowseOverview> result = browse_overview(source, cancel.get());
        if (result && !cancel->load()) {
            post([alive, this, key = std::move(source.key), overview = std::move(*result)]() mutable {
                // On the window's thread: shown if nothing changed meanwhile
                if (alive.expired() || key != m_overviewKey || !m_session.adopt_overview(std::move(overview), key)) {
                    return;
                }
                show_overview(m_session.overview());
                m_overviewShown = key;
            });
        }
        done->store(true);
    });
    m_overviewTasks.push_back(std::move(task));
}

//=============================================================================================================

void BrowseTraces::join_finished(bool all)
{
    for (auto it = m_overviewTasks.begin(); it != m_overviewTasks.end();) {
        if (all) {
            it->cancel->store(true);
        }
        if (all || it->done->load()) {
            if (it->thread.joinable()) {
                it->thread.join();
            }
            it = m_overviewTasks.erase(it);
        } else {
            ++it;
        }
    }
}

//=============================================================================================================

bool BrowseTraces::overview_ready() const
{
    return !m_overviewKey.empty() && m_overviewShown == m_overviewKey;
}

//=============================================================================================================

void BrowseTraces::show_overview(const BrowseOverview& binned)
{
    if (binned.bins <= 0) {
        m_browser->set_overview(nullptr);
        return;
    }
    auto overview = std::make_shared<TraceOverview>();
    overview->first_sample = binned.first_sample;
    overview->sample_count = binned.sample_count;
    overview->channels = static_cast<int>(binned.minimum.rows());
    overview->bins = binned.bins;
    overview->minimum.resize(static_cast<std::size_t>(binned.minimum.size()));
    overview->maximum.resize(static_cast<std::size_t>(binned.maximum.size()));
    for (Eigen::Index ch = 0; ch < binned.minimum.rows(); ++ch) {
        const auto row = static_cast<std::size_t>(ch) * static_cast<std::size_t>(binned.bins);
        for (Eigen::Index bin = 0; bin < binned.minimum.cols(); ++bin) {
            overview->minimum[row + static_cast<std::size_t>(bin)] = binned.minimum(ch, bin);
            overview->maximum[row + static_cast<std::size_t>(bin)] = binned.maximum(ch, bin);
        }
    }
    m_browser->set_overview(std::move(overview));
}

//=============================================================================================================

void BrowseTraces::apply_view()
{
    if (!m_session.is_open()) {
        return;
    }
    m_applying = true;
    const BrowseView& view = m_session.view();
    m_buffer->set_scale_map(scale_map());
    if (std::abs(m_browser->window_seconds() - view.duration) > 1e-6) {
        m_browser->set_window_seconds(view.duration);
        m_browser->set_zoom(1.0);
    }
    const int first = m_session.first_sample() + static_cast<int>(std::lround(view.start * m_session.sfreq()));
    if (std::abs(m_browser->first_visible_sample() - first) > 1) {
        m_browser->scroll_to_sample(first, false);
    }
    std::vector<std::string> names;
    if (view.selection != "All") {
        for (const auto& [name, channels] : m_session.selections()) {
            if (name == view.selection) {
                names.assign(channels.begin(), channels.end());
            }
        }
    }
    m_browser->set_channel_filter(std::move(names));
    m_browser->set_butterfly_mode(view.butterfly);
    m_browser->set_hide_bad_channels(view.hide_bads);
    m_browser->set_events_visible(view.events);
    m_browser->set_annotations_visible(view.annotations);
    m_browser->data_changed();
    m_applying = false;
}

//=============================================================================================================

void BrowseTraces::apply_markers()
{
    if (!m_session.is_open()) {
        m_browser->set_events({});
        m_browser->set_annotations({});
        return;
    }
    std::vector<TraceMarkers::Event> events;
    const Eigen::MatrixXi& matrix = m_session.events();
    events.reserve(static_cast<std::size_t>(matrix.rows()));
    for (Eigen::Index i = 0; i < matrix.rows(); ++i) {
        events.push_back(TraceMarkers::Event{matrix(i, 0), matrix(i, 2), browse_event_color(matrix(i, 2), m_theme), std::to_string(matrix(i, 2))});
    }
    m_browser->set_events(std::move(events));
    std::vector<TraceView::Annotation> annotations;
    for (const Annotation& annotation : m_session.annotations()) {
        const int start = m_session.first_sample() + static_cast<int>(std::lround(annotation.onset * m_session.sfreq()));
        const int end = m_session.first_sample() + static_cast<int>(std::lround((annotation.onset + annotation.duration) * m_session.sfreq()));
        const bool bad = annotation.description.size() >= 3 && (annotation.description[0] == 'B' || annotation.description[0] == 'b');
        // A label annotated with the Annotate tool in its colour; MNE-Python's files keep no colours, its browser colours by label too
        const auto chosen = m_annotationColors.find(annotation.description);
        const Color color = chosen != m_annotationColors.end() ? chosen->second : (bad ? m_theme.negative : m_theme.info);
        annotations.push_back(TraceView::Annotation{start, std::max(start, end), with_alpha(color, 60), annotation.description});
    }
    m_browser->set_annotations(std::move(annotations));
}

//=============================================================================================================

BrowseEvokedFigure::BrowseEvokedFigure(const BrowseSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Green))
{
    set_axes(true);
}

//=============================================================================================================

void BrowseEvokedFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    set_background(theme.surface);
    set_foreground(theme.muted_text);
    refresh();
}

//=============================================================================================================

void BrowseEvokedFigure::refresh()
{
    const std::vector<BrowseAverage>& averages = m_session.averages();
    m_data.clear();
    m_colors.clear();
    m_legend.clear();
    for (std::size_t c = 0; c < averages.size(); ++c) {
        const int id = !averages[c].event_ids.empty() ? averages[c].event_ids.front() : static_cast<int>(c) + 1;
        m_colors[averages[c].name] = browse_event_color(id, m_theme);
    }
    if (averages.empty() || averages.front().evoked.data.size() == 0) {
        set_axes(false);
        set_channels({});
        set_timing({});
        set_title({});
        changed();
        return;
    }
    // One condition with its global field power: the one of the view, else the first
    const std::string& wanted = m_session.view().evoked_condition;
    const auto chosen = std::ranges::find(averages, wanted, &BrowseAverage::name);
    const BrowseAverage& average = chosen != averages.end() ? *chosen : averages.front();
    const std::string type = m_session.view().evoked_type;
    const Evoked& evoked = average.evoked;
    const Info& info = evoked.info;
    m_data.push_back(evoked.data);
    m_legend.emplace_back(average.name, evoked.nave);
    const Color color = m_colors[average.name];
    std::vector<Channel> channels;
    std::vector<int> rows;
    int shown = 0;
    for (std::size_t row = 0; row < info.chs.size() && static_cast<Eigen::Index>(row) < evoked.data.rows(); ++row) {
        const ChannelInfo& ch = info.chs[row];
        Channel channel;
        channel.kind = ch.kind;
        channel.unit = ch.unit;
        channel.bad = info.isBad(ch.ch_name);
        channel.color = with_alpha(m_theme.muted_text, 90);
        channel.averages.push_back(Average{average.name, m_data.front().data() + row, static_cast<int>(evoked.data.cols()), static_cast<int>(evoked.data.rows())});
        shown += of_type(ch, type) && !channel.bad ? 1 : 0;
        rows.push_back(static_cast<int>(row));
        channels.push_back(std::move(channel));
    }
    set_axes(true);
    set_gfp(true);
    set_scale_map(evoked_scales({average}, type));
    set_channels(std::move(channels));
    set_selected_channels(std::move(rows));
    set_modality_map({{"GRAD", type == "grad"}, {"MAG", type == "mag"}, {"EEG", type == "eeg"}, {"EOG", false}, {"MISC", false}});
    set_average_activation({{average.name, true}});
    set_average_colors({{average.name, color}});
    Timing timing;
    timing.samples = static_cast<int>(evoked.data.cols());
    timing.pre_stim_samples = static_cast<int>(std::count_if(evoked.times.begin(), evoked.times.end(), [](float t) { return t < 0.0f; }));
    timing.sfreq = info.sfreq;
    timing.baseline_from = evoked.baseline.first;
    timing.baseline_to = evoked.baseline.second;
    timing.time_spacers = false;
    set_timing(timing);
    set_title({});
    m_header = std::format("{} \xC2\xB7 {} \xC2\xB7 {} good channels \xC2\xB7 N = {}", average.name, type_title(type), shown, evoked.nave);
    changed();
}

//=============================================================================================================

void BrowseEvokedFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const
{
    canvas.fill_rect(Rect{0.0, 0.0, canvas.width(), canvas.height()}, Brush::solid(m_theme.surface));
    if (m_legend.empty()) {
        canvas.set_font(m_theme.font(m_theme.title_font_size, true));
        canvas.set_pen(m_theme.muted_text);
        canvas.draw_text(Rect{0.0, canvas.height() / 2.0 - 30.0, canvas.width(), 24.0}, Align::Center, "No averages yet");
        canvas.set_font(m_theme.font(m_theme.font_size));
        canvas.set_pen(m_theme.subtle_text);
        canvas.draw_text(Rect{0.0, canvas.height() / 2.0, canvas.width(), 20.0}, Align::Center, "Average the epochs in the Average step");
        return;
    }
    ButterflyFigure::draw(canvas, metrics, font);
}

//=============================================================================================================

BrowseTopographyFigure::BrowseTopographyFigure(const BrowseSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Green))
{
}

//=============================================================================================================

void BrowseTopographyFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    set_signal_color(theme.accent);
}

//=============================================================================================================

void BrowseTopographyFigure::refresh(const std::map<std::string, Color>& colors)
{
    const std::vector<BrowseAverage>& averages = m_session.averages();
    m_data.clear();
    std::vector<Channel> channels;
    if (averages.empty()) {
        set_channels({});
        AverageLayoutFigure::refresh();
        return;
    }
    const std::string type = m_session.view().evoked_type;
    const Evoked& first = averages.front().evoked;
    for (const BrowseAverage& average : averages) {
        m_data.push_back(average.evoked.data);
    }
    std::map<std::string, bool> activation;
    for (const BrowseAverage& average : averages) {
        activation[average.name] = average.evoked.data.rows() == first.data.rows() && average.evoked.data.cols() == first.data.cols();
    }
    const auto& layout = m_session.layout();
    for (std::size_t row = 0; row < first.info.chs.size() && static_cast<Eigen::Index>(row) < first.data.rows(); ++row) {
        const ChannelInfo& ch = first.info.chs[row];
        const auto position = layout.find(ch.ch_name);
        if (!of_type(ch, type) || position == layout.end()) {
            continue;
        }
        Channel channel;
        channel.name = ch.ch_name;
        channel.number = static_cast<int>(row);
        // Layout units (Vectorview sensors about 13 apart) to those of AverageLayout::box_at (boxes 0.75 wide, 1 apart)
        channel.position = Point{position->second.first / 11.0, position->second.second / 11.0};
        channel.kind = ch.kind;
        channel.unit = ch.unit;
        channel.bad = first.info.isBad(ch.ch_name);
        channel.first_sample = first.first;
        for (std::size_t c = 0; c < m_data.size(); ++c) {
            if (activation[averages[c].name]) {
                channel.averages.push_back(Average{averages[c].name, m_data[c].data() + row, static_cast<int>(m_data[c].cols()), static_cast<int>(m_data[c].rows())});
            }
        }
        channels.push_back(std::move(channel));
    }
    set_scale_map(evoked_scales(averages, type, 0.9));
    set_average_colors(colors);
    set_average_activation(activation);
    set_channels(std::move(channels));
    m_legend.clear();
    for (const BrowseAverage& average : averages) {
        const auto color = colors.find(average.name);
        m_legend.emplace_back(std::format("{}  N={}", average.name, average.evoked.nave), color != colors.end() ? color->second : m_theme.accent);
    }
    AverageLayoutFigure::refresh();
}

//=============================================================================================================

void BrowseTopographyFigure::draw(Canvas& canvas, const TextMetrics& /*metrics*/, const Font& font) const
{
    // The tiles of AverageLayout in the colours of the theme: a faint zero line and stimulus mark, the conditions in
    // their colours, the channel name above in muted text, bad channels faded
    const AverageLayout layout = average_layout();
    canvas.save();
    canvas.set_antialiasing(true);
    Font nameFont = font;
    nameFont.pixel_size = 0.0;
    for (const AverageTile& tile : layout.tiles()) {
        canvas.set_opacity(tile.bad ? 0.25 : 1.0);
        const Rect& box = tile.box;
        const double centerY = box.y + box.height / 2.0;
        canvas.set_pen(Pen{m_theme.separator, 0});
        canvas.draw_line(Point{box.x, centerY}, Point{box.x + box.width, centerY});
        if (tile.columns > 0) {
            const double stimX = box.x + std::abs(tile.stim_sample) * box.width / static_cast<double>(tile.columns);
            canvas.set_pen(Pen{m_theme.border_strong, 0});
            canvas.draw_line(Point{stimX, box.y + box.height * 0.15}, Point{stimX, box.y + box.height * 0.85});
        }
        const double halfH = box.height / 2.0;
        const double scaleY = tile.max_value > 0.0 ? halfH / tile.max_value : 0.0;
        for (const AverageTile::Trace& trace : tile.traces) {
            if (trace.samples.empty() || tile.bad) {
                continue;
            }
            const double xStep = box.width / static_cast<double>(trace.samples.size());
            std::vector<Point> path;
            path.reserve(trace.samples.size());
            for (std::size_t i = 0; i < trace.samples.size(); ++i) {
                path.push_back(Point{box.x + static_cast<double>(i) * xStep, centerY - std::clamp(trace.samples[i] * scaleY, -halfH, halfH)});
            }
            canvas.set_pen(Pen{trace.color, 0});
            canvas.draw_polyline(path);
        }
        nameFont.point_size = tile.name_size;
        canvas.set_font(nameFont);
        canvas.set_pen(m_theme.muted_text);
        canvas.draw_text(Rect{box.x, box.y - tile.name_size, box.width, static_cast<double>(tile.name_size)}, Align::Left | Align::Top, tile.name);
    }
    canvas.restore();
    if (m_legend.empty()) {
        return;
    }
    // Every condition and its colour in the top left corner, sized with the figure, which the view scales to fit
    const Rect area = bounds();
    const double size = std::max(area.width / 80.0, 10.0);
    const Font label = m_theme.font(size);
    double y = area.top();
    const double x = area.left();
    for (const auto& [text, color] : m_legend) {
        canvas.set_pen(Pen{color, size / 5.0});
        canvas.draw_line(Point{x, y + size * 0.7}, Point{x + size * 1.5, y + size * 0.7});
        canvas.set_font(label);
        canvas.set_pen(m_theme.text);
        canvas.draw_text(Rect{x + size * 2.0, y, size * 20.0, size * 1.4}, Align::Left | Align::VCenter, text);
        y += size * 1.5;
    }
}

//=============================================================================================================

BrowseFilterFigure::BrowseFilterFigure(const BrowseSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Green))
{
}

//=============================================================================================================

void BrowseFilterFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    refresh();
}

//=============================================================================================================

void BrowseFilterFigure::refresh()
{
    m_taps = 0;
    m_problem.clear();
    if (!m_session.is_open()) {
        FilterResponsePlot plot;
        plot.set_colors(m_theme.accent_foreground, m_theme.negative);
        set_plot(plot);
        return;
    }
    const RawFilter& filter = m_session.filter();
    const Expected<RawFilterDesign> designed = design_raw_filter(m_session.sfreq(), filter, m_session.samples());
    std::vector<const DesignedFilter*> filters;
    std::string title;
    if (!designed) {
        m_problem = designed.error().what();
    } else {
        if (designed->band) {
            filters.push_back(&*designed->band);
        }
        if (designed->notch) {
            filters.push_back(&*designed->notch);
        }
        if (designed->band) {
            const DesignedFilter& b = *designed->band;
            m_taps = b.is_fir() ? static_cast<int>(b.fir.size()) : 0;
            // The band, the family with its length or order, the application
            const auto edges = [&]() {
                switch (b.band) {
                    case FilterBand::LowPass:
                        return std::format("Low-pass {:g} Hz", filter.lowpass);
                    case FilterBand::HighPass:
                        return std::format("High-pass {:g} Hz", filter.highpass);
                    case FilterBand::BandPass:
                        return std::format("Band-pass {:g}\xE2\x80\x93{:g} Hz", filter.highpass, filter.lowpass);
                    case FilterBand::BandStop:
                        return std::format("Band-stop {:g}\xE2\x80\x93{:g} Hz", filter.lowpass, filter.highpass);
                }
                return std::string();
            };
            const std::string family = b.design.family == FilterFamily::FirWindow ? std::format("FIR window, {} taps", b.fir.size())
                : b.design.family == FilterFamily::FirEquiripple                  ? std::format("FIR equiripple, {} taps", b.fir.size())
                                                                                  : std::format("IIR {}, order {}", filter_family_name(b.design.family), b.order);
            const bool zero = b.phase == FilterPhase::Zero || b.phase == FilterPhase::ZeroDouble;
            title = std::format("{}, {}, {}", edges(), family, zero ? "zero phase" : "causal");
        }
        if (designed->notch) {
            std::string lines;
            for (const double f : filter.notch) {
                lines += (lines.empty() ? "" : ", ") + std::format("{:g}", f);
            }
            title += std::format("{}notch {} Hz", title.empty() ? "" : " \xC2\xB7 ", lines);
        }
        if (!filter.active) {
            title += " \xC2\xB7 off";
        }
    }
    // Set the colours first: set_filters keeps them
    set_colors(m_theme.accent_foreground, m_theme.negative);
    set_filters(filters, title);
}

//=============================================================================================================

void BrowseFilterFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const
{
    canvas.fill_rect(Rect{0.0, 0.0, canvas.width(), canvas.height()}, Brush::solid(m_theme.surface));
    if (!m_problem.empty()) {
        canvas.set_font(m_theme.font(m_theme.title_font_size, true));
        canvas.set_pen(m_theme.negative);
        canvas.draw_text(Rect{0.0, canvas.height() / 2.0 - 30.0, canvas.width(), 24.0}, Align::Center, "The filter cannot be realised");
        canvas.set_font(m_theme.font(m_theme.font_size));
        canvas.set_pen(m_theme.subtle_text);
        canvas.draw_text(Rect{0.0, canvas.height() / 2.0, canvas.width(), 20.0}, Align::Center, m_problem);
        return;
    }
    if (!m_session.is_open() || m_session.filter().empty()) {
        canvas.set_font(m_theme.font(m_theme.title_font_size, true));
        canvas.set_pen(m_theme.muted_text);
        canvas.draw_text(Rect{0.0, canvas.height() / 2.0 - 30.0, canvas.width(), 24.0}, Align::Center, "No filter");
        canvas.set_font(m_theme.font(m_theme.font_size));
        canvas.set_pen(m_theme.subtle_text);
        canvas.draw_text(Rect{0.0, canvas.height() / 2.0, canvas.width(), 20.0}, Align::Center, "Set a high-pass, a low-pass or a notch in the Filter step");
        return;
    }
    FilterResponseFigure::draw(canvas, metrics, font);
}

//=============================================================================================================

BrowseCovarianceFigure::BrowseCovarianceFigure(const BrowseSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Green))
{
}

//=============================================================================================================

void BrowseCovarianceFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed();
}

//=============================================================================================================

void BrowseCovarianceFigure::refresh()
{
    m_blocks.clear();
    m_caption.clear();
    const std::optional<BrowseCovariance>& covariance = m_session.covariance();
    if (!covariance) {
        changed();
        return;
    }
    const Covariance& cov = covariance->covariance;
    const Info& info = m_session.info();
    for (const char* type : {"grad", "mag", "eeg"}) {
        std::vector<Eigen::Index> rows;
        for (std::size_t i = 0; i < cov.names.size(); ++i) {
            const int k = info.channelIndex(cov.names[i]);
            if (k >= 0 && type_of(info, k) == type) {
                rows.push_back(static_cast<Eigen::Index>(i));
            }
        }
        if (rows.empty()) {
            continue;
        }
        const auto n = static_cast<Eigen::Index>(rows.size());
        Eigen::MatrixXd block(n, n);
        double diagonal = 0.0;
        for (Eigen::Index i = 0; i < n; ++i) {
            for (Eigen::Index j = 0; j < n; ++j) {
                block(i, j) = cov.data(rows[static_cast<std::size_t>(i)], rows[static_cast<std::size_t>(j)]);
            }
            diagonal += block(i, i);
        }
        const double largest = std::max(block.cwiseAbs().maxCoeff(), 1e-300);
        Block shown;
        shown.title = std::format("{} \xC2\xB7 {}", std::string(type) == "grad" ? "Grad" : (std::string(type) == "mag" ? "Mag" : "EEG"), n);
        const char* unit = std::string(type) == "grad" ? "fT/cm" : (std::string(type) == "mag" ? "fT" : "\xC2\xB5V");
        shown.noise = std::format("{:.1f} {}", std::sqrt(diagonal / static_cast<double>(n)) / browse_display_unit(type), unit);
        shown.image.set_data(block / largest);
        shown.image.set_colormap("red_blue");
        shown.image.set_color_range(-1.0, 1.0);
        m_blocks.push_back(std::move(shown));
    }
    m_caption = std::format("{} \xC2\xB7 {} {}", covariance->source == "raw" ? "From the raw data" : "From epochs before the stimulus", covariance->segments,
                            covariance->source == "raw" ? "segments" : "epochs");
    m_detail = std::format("{} channels \xC2\xB7 {} degrees of freedom", cov.names.size(), cov.nfree);
    changed();
}

//=============================================================================================================

Rect BrowseCovarianceFigure::bounds() const
{
    return {0.0, 0.0, m_width, m_height};
}

//=============================================================================================================

void BrowseCovarianceFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

void BrowseCovarianceFigure::draw(Canvas& canvas, const TextMetrics& /*metrics*/, const Font& /*font*/) const
{
    canvas.fill_rect(Rect{0.0, 0.0, m_width, m_height}, Brush::solid(m_theme.surface));
    if (m_blocks.empty()) {
        canvas.set_font(m_theme.font(m_theme.title_font_size, true));
        canvas.set_pen(m_theme.muted_text);
        canvas.draw_text(Rect{0.0, m_height / 2.0 - 30.0, m_width, 24.0}, Align::Center, "No noise covariance yet");
        canvas.set_font(m_theme.font(m_theme.font_size));
        canvas.set_pen(m_theme.subtle_text);
        canvas.draw_text(Rect{0.0, m_height / 2.0, m_width, 20.0}, Align::Center, "Compute it in the Covariance step");
        return;
    }
    const double padding = 16.0;
    const double top = 58.0;
    const double label = 40.0;
    // The number of columns that gives the largest matrices
    const auto count = static_cast<int>(m_blocks.size());
    int columns = 1;
    double side = 0.0;
    for (int c = 1; c <= count; ++c) {
        const int rows = (count + c - 1) / c;
        const double fit = std::min((m_width - padding * (c + 1)) / c, (m_height - top - padding - rows * label) / rows - padding);
        if (fit > side) {
            side = fit;
            columns = c;
        }
    }
    side = std::max(side, 24.0);
    canvas.set_font(m_theme.font(m_theme.font_size, true));
    canvas.set_pen(m_theme.text);
    canvas.draw_text(Rect{padding, 8.0, m_width - 2.0 * padding, 20.0}, Align::Left | Align::VCenter, m_caption);
    canvas.set_font(m_theme.font(m_theme.caption_font_size));
    canvas.set_pen(m_theme.muted_text);
    canvas.draw_text(Rect{padding, 28.0, m_width - 2.0 * padding, 18.0}, Align::Left | Align::VCenter, m_detail);
    const double total = side * columns + padding * (columns - 1);
    const double left = std::max(padding, (m_width - total) / 2.0);
    for (int i = 0; i < count; ++i) {
        const Block& block = m_blocks[static_cast<std::size_t>(i)];
        const double x = left + (i % columns) * (side + padding);
        const double y = top + (i / columns) * (side + label + padding);
        const Rect image{x, y, side, side};
        if (block.image.image()) {
            canvas.draw_image(image, block.image.image(), false);
        }
        canvas.set_pen(Pen{m_theme.border, 1.0});
        canvas.set_brush(Brush{});
        canvas.draw_rect(image);
        canvas.set_font(m_theme.font(m_theme.font_size, true));
        canvas.set_pen(m_theme.text);
        canvas.draw_text(Rect{x, y + side + 4.0, side, 18.0}, Align::HCenter | Align::VCenter, block.title);
        canvas.set_font(m_theme.mono_font(m_theme.caption_font_size));
        canvas.set_pen(m_theme.muted_text);
        canvas.draw_text(Rect{x, y + side + 21.0, side, 16.0}, Align::HCenter | Align::VCenter, block.noise);
    }
}
