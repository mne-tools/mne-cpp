//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrowseSession: the open recording of MNE Browse and everything done with it.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "browse_session.h"

#include <mne/base/base.h>
#include <mne/channels/channels.h>
#include <mne/io/io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <numbers>
#include <numeric>
#include <set>
#include <type_traits>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return @p events sorted by sample (stable, so events of the same sample keep their order). */
MatrixXi sorted_events(const MatrixXi& events)
{
    if (events.rows() < 2) {
        return events;
    }
    std::vector<Index> order(static_cast<std::size_t>(events.rows()));
    std::iota(order.begin(), order.end(), Index{0});
    std::ranges::stable_sort(order, [&](Index a, Index b) { return events(a, 0) < events(b, 0); });
    MatrixXi sorted(events.rows(), events.cols());
    for (Index i = 0; i < events.rows(); ++i) {
        sorted.row(i) = events.row(order[static_cast<std::size_t>(i)]);
    }
    return sorted;
}

/** @return Whether @p text starts with "bad" in any case. */
bool is_bad_description(const std::string& text)
{
    return text.size() >= 3 && (text[0] == 'b' || text[0] == 'B') && (text[1] == 'a' || text[1] == 'A') && (text[2] == 'd' || text[2] == 'D');
}

/** @return @p path with "-eve.fif" in place of ".fif" (mne_browse_raw's event file of a raw file). */
std::filesystem::path event_file_of(const std::filesystem::path& path)
{
    std::filesystem::path events = path;
    return events.replace_filename(path_from_utf8(utf8_from_path(path.stem()) + "-eve.fif"));
}

/** Filter only the requested columns into their destination, batching rows so even long margins need not be held for every channel. */
class FilteredSamples
{
public:
    FilteredSamples(const MatrixXd& data, std::vector<int> picks, double sfreq, const RawFilter& filter, bool display = false)
    : m_data(data)
    , m_picks(std::move(picks))
    {
        if (m_picks.empty()) {
            return;
        }
        m_design = design_raw_filter(sfreq, filter, data.cols()).value_or(RawFilterDesign{});
        // FIR support adds across cascaded stages. Only the display uses the estimated IIR settling time;
        // analysis and export must see the full recursive history in both directions.
        const bool recursive = (m_design.band && !m_design.band->is_fir()) || (m_design.notch && !m_design.notch->is_fir());
        m_margin = recursive && !display ? data.cols() : raw_filter_margin(sfreq, filter);
    }

    void read(Index from, Ref<MatrixXd> out) const
    {
        out = m_data.middleCols(from, out.cols());
        if (m_picks.empty() || out.cols() == 0) {
            return;
        }
        const Index before = std::min(m_margin, from);
        const Index after = std::min(m_margin, m_data.cols() - from - out.cols());
        const Index width = before + out.cols() + after;
        // About 2 MiB per batch (at least one channel), on at most half the pool as for the traces.
        constexpr Index batchSamples = 2 * 1024 * 1024 / sizeof(double);
        const Index batch = std::max<Index>(1, batchSamples / width);
        ThreadPool& pool = ThreadPool::global();
        const std::size_t workers = std::clamp<std::size_t>(pool.thread_count() / 2, 1, m_picks.size());
        pool.parallel_for(0, workers, [&](std::size_t worker) {
            const Index end = static_cast<Index>((worker + 1) * m_picks.size() / workers);
            for (Index row = static_cast<Index>(worker * m_picks.size() / workers); row < end; row += batch) {
                mne::Matrix<double> block(std::min(batch, end - row), width);
                const auto* picks = m_picks.data() + row;
                for (Index t = 0; t < width; ++t) {
                    for (std::size_t i = 0; i < block.extent(0); ++i) {
                        block[i, t] = m_data(picks[i], from - before + t);
                    }
                }
                if (m_design.band) {
                    block = apply_filter(*m_design.band, block);
                }
                if (m_design.notch) {
                    block = apply_filter(*m_design.notch, block);
                }
                for (Index t = 0; t < out.cols(); ++t) {
                    for (std::size_t i = 0; i < block.extent(0); ++i) {
                        out(picks[i], t) = block[i, before + t];
                    }
                }
            }
        });
    }

private:
    const MatrixXd& m_data;
    std::vector<int> m_picks;
    RawFilterDesign m_design;
    Index m_margin = 0;
};

/** @return A block for display, with the active SSP directions removed after filtering. */
MatrixXd trace_block(const BrowseTraceInput& input, const FilteredSamples& samples, Index from, Index count)
{
    MatrixXd out(input.data->rows(), count);
    samples.read(from, out);
    if (input.removed_u.cols() > 0) {
        const MatrixXd removed = input.removed_w * out;
        out.noalias() -= input.removed_u * removed;
    }
    return out;
}

/** @return Whether @p info is of the MNE sample data (sample_audvis_raw.fif and its copies): measured on 2002-12-03 at 19:01:10.720100 UTC. */
bool is_mne_sample(const Info& info)
{
    return info.meas_date[0] == 1038942070 && info.meas_date[1] == 720100;
}

/** The event ids of the MNE sample data as MNE-Python's tutorials name them; the first four are its stimulus conditions. */
const std::vector<std::pair<int, std::string>>& mne_sample_event_ids()
{
    static const std::vector<std::pair<int, std::string>> ids{{1, "auditory/left"}, {2, "auditory/right"}, {3, "visual/left"}, {4, "visual/right"}, {5, "smiley"}, {32, "buttonpress"}};
    return ids;
}

/** @return The ids of @p events, ascending. */
std::set<int> event_ids_of(const MatrixXi& events)
{
    std::set<int> ids;
    for (Index i = 0; i < events.rows(); ++i) {
        ids.insert(events(i, 2));
    }
    return ids;
}

/** @return @p ids as "1, 2, 3". */
std::string id_list(const std::set<int>& ids)
{
    std::string text;
    for (const int id : ids) {
        text += (text.empty() ? "" : ", ") + std::to_string(id);
    }
    return text.empty() ? std::string("none") : text;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::map<std::string, double> mne::browse_default_scales()
{
    // The amplitude at the edge of a channel's lane, as the scalings of MNE-Python's raw.plot and RawTraceBuffer
    return {{"grad", 400.0}, {"mag", 1200.0}, {"eeg", 30.0}, {"eog", 150.0}, {"ecg", 1.0}, {"emg", 1.0}, {"stim", 5.0}, {"misc", 1.0}};
}

//=============================================================================================================

double mne::browse_display_unit(const std::string& type)
{
    if (type == "grad") {
        return 1e-13; // fT/cm
    }
    if (type == "mag") {
        return 1e-15; // fT
    }
    if (type == "eeg" || type == "eog") {
        return 1e-6; // uV
    }
    if (type == "ecg" || type == "emg") {
        return 1e-3; // mV
    }
    return 1.0;
}

//=============================================================================================================

std::optional<BrowseOverview> mne::browse_overview(const BrowseTraceInput& input, const std::atomic<bool>* cancel)
{
    if (!input.data || input.bins <= 0 || input.data->cols() < input.bins) {
        return std::nullopt;
    }
    const MatrixXd& data = *input.data;
    BrowseOverview overview;
    overview.first_sample = input.first_sample;
    overview.sample_count = static_cast<int>(data.cols());
    overview.bins = input.bins;
    overview.minimum.resize(data.rows(), input.bins);
    overview.maximum.resize(data.rows(), input.bins);
    const FilteredSamples samples(data, input.filtered, input.sfreq, input.filter, true);
    int bin = 0;
    for (int from = 0; from < overview.sample_count;) {
        if (cancel != nullptr && cancel->load()) {
            return std::nullopt;
        }
        const int count = std::min<int>(BrowseSession::processing_columns, overview.sample_count - from);
        const int first = input.first_sample + from;
        const MatrixXd block = trace_block(input, samples, from, count);
        // A bin can straddle a block boundary or even span the whole recording.
        for (int at = first; at < first + count;) {
            const int end = std::min(first + count, overview.bin_start(bin + 1));
            const auto part = block.middleCols(at - first, end - at);
            auto low = overview.minimum.col(bin);
            auto high = overview.maximum.col(bin);
            if (at == overview.bin_start(bin)) {
                low = part.rowwise().minCoeff().cast<float>();
                high = part.rowwise().maxCoeff().cast<float>();
            } else {
                low = low.cwiseMin(part.rowwise().minCoeff().cast<float>());
                high = high.cwiseMax(part.rowwise().maxCoeff().cast<float>());
            }
            at = end;
            if (at == overview.bin_start(bin + 1)) {
                ++bin;
            }
        }
        from += count;
    }
    return overview;
}

//=============================================================================================================

MatrixXd mne::browse_segment(const BrowseTraceInput& input, int first, int last)
{
    if (!input.data) {
        return {};
    }
    const MatrixXd& data = *input.data;
    const int end = input.first_sample + static_cast<int>(data.cols()) - 1;
    first = std::max(first, input.first_sample);
    last = std::min(last, end);
    if (last < first) {
        return MatrixXd(data.rows(), 0);
    }
    const int count = last - first + 1;
    const FilteredSamples samples(data, input.filtered, input.sfreq, input.filter, true);
    return trace_block(input, samples, first - input.first_sample, count);
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrowseSession::BrowseSession() = default;

//=============================================================================================================

BrowseSession::~BrowseSession() = default;

//=============================================================================================================

Expected<void> BrowseSession::open(const std::filesystem::path& path)
{
    // Read first: a file that cannot be read leaves the open recording and what was done with it
    Expected<Raw> read = read_raw(path);
    if (!read) {
        return std::unexpected(read.error());
    }
    auto raw = std::make_shared<Raw>(std::move(*read));
    MatrixXd data;
    MatrixXd times;
    if (raw->last_samp < raw->first_samp || !raw->read_raw_segment(data, times, raw->first_samp, raw->last_samp)) {
        return fail(ErrorCode::Format, "the data of {} cannot be read", utf8_from_path(path));
    }
    reset();
    m_file = path;
    m_info = raw->info;
    m_data = std::make_shared<const MatrixXd>(std::move(data));
    m_raw = std::move(raw);
    for (Projection& proj : m_info.projs) {
        proj.active = true;
    }
    load_selections();
    load_layout();
    m_view = BrowseView{};
    m_view.scales = browse_default_scales();
    m_view.duration = std::min(m_view.duration, samples() / sfreq());
    // The annotations of the file, placed from the first sample as mne.io.Raw.get_annotation_spans does
    const auto [onsets, ends] = m_raw->get_annotation_spans();
    for (std::size_t k = 0; k < m_raw->annotations.size(); ++k) {
        Annotation annotation = m_raw->annotations[k];
        annotation.onset = onsets(static_cast<Eigen::Index>(k));
        m_annotations.push_back(std::move(annotation));
    }
    bool eventsRead = false;
    if (const std::filesystem::path eventFile = event_file_of(path); std::filesystem::exists(eventFile)) {
        if (Expected<MatrixXi> events = read_events(eventFile)) {
            m_events = sorted_events(*events);
            eventsRead = true;
        }
    }
    if (!eventsRead && !default_stim_channel().empty()) {
        if (const std::string channel = default_stim_channel(); !channel.empty()) {
            if (Expected<Events> found = Events::find_events(*m_raw, channel)) {
                m_events = sorted_events(found->events);
            }
        }
    }
    for (const Change change : {Change::Bads, Change::Events, Change::Annotations, Change::Projectors}) {
        m_savedForms[change] = saved_form(change);
    }
    notify(Change::Recording);
    return {};
}

//=============================================================================================================

void BrowseSession::close()
{
    const bool wasOpen = is_open();
    reset();
    if (wasOpen) {
        notify(Change::Recording);
    }
}

//=============================================================================================================

void BrowseSession::reset()
{
    m_file.clear();
    m_raw.reset();
    m_info = Info();
    m_data = std::make_shared<const MatrixXd>();
    m_filter = RawFilter();
    m_events.resize(0, 3);
    m_annotations.clear();
    m_averages.clear();
    m_conditions.reset();
    m_covariance.reset();
    m_overview = BrowseOverview{};
    m_overviewKey.clear();
    m_projector.reset();
    m_projectorRemoval.reset();
    m_view = BrowseView{};
    m_selections.clear();
    m_layout.clear();
    m_layoutName.clear();
    m_unsaved.clear();
    m_savedForms.clear();
}

//=============================================================================================================

int BrowseSession::add_listener(Listener listener)
{
    const int id = m_nextListener++;
    m_listeners.emplace_back(id, std::move(listener));
    return id;
}

//=============================================================================================================

void BrowseSession::remove_listener(int id)
{
    std::erase_if(m_listeners, [id](const auto& entry) { return entry.first == id; });
}

//=============================================================================================================

void BrowseSession::notify(Change change)
{
    if (change != Change::View) {
        ++m_analysisRevision;
    }
    if (change == Change::Recording || change == Change::Filter || change == Change::Projectors || change == Change::Bads) {
        ++m_traceRevision;
    }
    // A listener may add or remove listeners
    const std::vector<std::pair<int, Listener>> listeners = m_listeners;
    for (const auto& [id, listener] : listeners) {
        if (listener) {
            listener(change);
        }
    }
}

//=============================================================================================================

void BrowseSession::changed(Change change)
{
    m_unsaved.insert(change);
    notify(change);
}

//=============================================================================================================

JSONObject mne::browse_annotation_json(const Annotation& annotation)
{
    JSONObject row{{"onset", annotation.onset}, {"duration", annotation.duration}, {"description", annotation.description}};
    if (!annotation.extras.empty()) {
        JSONObject extras;
        for (const auto& [key, value] : annotation.extras) {
            std::visit([&](const auto& item) {
                if constexpr (std::is_same_v<std::decay_t<decltype(item)>, std::monostate>) {
                    extras.insert(key, nullptr);
                } else {
                    extras.insert(key, item);
                }
            },
                       value);
        }
        row.insert("extras", std::move(extras));
    }
    return row;
}

//=============================================================================================================

std::string BrowseSession::saved_form(Change change) const
{
    std::string form;
    switch (change) {
        case Change::Bads:
            form = join(m_info.bads, "\n");
            break;
        case Change::Events:
            for (Index i = 0; i < m_events.rows(); ++i) {
                form += std::format("{} {} {}\n", m_events(i, 0), m_events(i, 1), m_events(i, 2));
            }
            break;
        case Change::Annotations:
            for (const Annotation& annotation : m_annotations) {
                form += JSONDocument(browse_annotation_json(annotation)).to_json(JSONDocument::Compact);
            }
            break;
        case Change::Projectors:
            for (const Projection& proj : m_info.projs) {
                form += std::format("{} {} {} {}x{} {}\n", proj.desc, proj.kind, proj.active, proj.data.nrow, proj.data.ncol, proj.data.data.sum());
            }
            break;
        default:
            break;
    }
    return form;
}

//=============================================================================================================

bool BrowseSession::is_unsaved(Change change) const
{
    if (!m_unsaved.contains(change)) {
        return false;
    }
    // Work taken back to what the file or the last save holds, e.g. by undo, is not unsaved
    const auto saved = m_savedForms.find(change);
    return saved == m_savedForms.end() || saved->second != saved_form(change);
}

//=============================================================================================================

std::vector<std::pair<std::string, std::string>> BrowseSession::unsaved() const
{
    std::vector<std::pair<std::string, std::string>> work;
    if (!is_open()) {
        return work;
    }
    if (is_unsaved(Change::Bads)) {
        work.emplace_back("Bad channels", m_info.bads.empty() ? std::string("none") : std::format("{}: {}", m_info.bads.size(), join(m_info.bads, ", ")));
    }
    if (is_unsaved(Change::Annotations)) {
        work.emplace_back("Annotations", std::to_string(m_annotations.size()));
    }
    if (is_unsaved(Change::Events)) {
        work.emplace_back("Events", std::to_string(m_events.rows()));
    }
    if (is_unsaved(Change::Projectors)) {
        const auto on = std::ranges::count_if(m_info.projs, [](const Projection& proj) { return proj.active; });
        work.emplace_back("Projectors", std::format("{} ({} on)", m_info.projs.size(), on));
    }
    if (m_unsaved.contains(Change::Averages) && !m_averages.empty()) {
        work.emplace_back("Averages", std::to_string(m_averages.size()));
    }
    if (m_unsaved.contains(Change::Covariance) && m_covariance) {
        work.emplace_back("Noise covariance", m_covariance->source == "raw" ? "of the raw data" : "of the epochs");
    }
    return work;
}

//=============================================================================================================

void BrowseSession::set_saved(std::initializer_list<Change> changes) const
{
    std::size_t erased = 0;
    for (const Change change : changes) {
        erased += m_unsaved.erase(change);
        if (change == Change::Bads || change == Change::Events || change == Change::Annotations || change == Change::Projectors) {
            m_savedForms[change] = saved_form(change);
        }
    }
    if (erased > 0 && m_savedListener) {
        m_savedListener();
    }
}

//=============================================================================================================

void BrowseSession::set_saved_listener(std::function<void()> listener)
{
    m_savedListener = std::move(listener);
}

//=============================================================================================================

const BrowseView& BrowseSession::view() const noexcept
{
    return m_view;
}

//=============================================================================================================

Expected<void> BrowseSession::set_view(BrowseView view)
{
    if (!(view.duration > 0.0)) {
        return fail(ErrorCode::InvalidArgument, "the time window must be longer than 0 s");
    }
    if (std::ranges::none_of(m_selections, [&](const auto& selection) { return selection.first == view.selection; }) && !(m_selections.empty() && view.selection == "All")) {
        return fail(ErrorCode::InvalidArgument, "there is no channel selection '{}'", view.selection);
    }
    const std::map<std::string, double> defaults = browse_default_scales();
    for (const auto& [type, scale] : view.scales) {
        if (!defaults.contains(type) || !(scale > 0.0)) {
            return fail(ErrorCode::InvalidArgument, "the scale of '{}' must be a positive value of a channel type", type);
        }
    }
    if (view.evoked_type != "grad" && view.evoked_type != "mag" && view.evoked_type != "eeg") {
        return fail(ErrorCode::InvalidArgument, "the averages show 'grad', 'mag' or 'eeg', not '{}'", view.evoked_type);
    }
    if (view.evoked_layout != "butterfly" && view.evoked_layout != "topography") {
        return fail(ErrorCode::InvalidArgument, "the averages are drawn as 'butterfly' or 'topography', not '{}'", view.evoked_layout);
    }
    if (is_open()) {
        const double length = samples() / sfreq();
        view.duration = std::min(view.duration, length);
        view.start = std::clamp(view.start, 0.0, std::max(0.0, length - view.duration));
    }
    if (view == m_view) {
        return {};
    }
    m_view = std::move(view);
    notify(Change::View);
    return {};
}

//=============================================================================================================

const std::vector<std::pair<std::string, StringList>>& BrowseSession::selections() const noexcept
{
    return m_selections;
}

//=============================================================================================================

const std::map<std::string, std::pair<double, double>>& BrowseSession::layout() const noexcept
{
    return m_layout;
}

//=============================================================================================================

const std::string& BrowseSession::layout_name() const noexcept
{
    return m_layoutName;
}

//=============================================================================================================

void BrowseSession::load_selections()
{
    m_selections.clear();
    std::map<std::string, StringList> byType;
    for (int k = 0; k < m_info.nchan; ++k) {
        std::string type;
        try {
            type = m_info.channel_type(k);
        } catch (const std::invalid_argument&) {
            type = "misc";
        }
        byType[type].push_back(m_info.ch_names[static_cast<std::size_t>(k)]);
    }
    m_selections.emplace_back("All", m_info.ch_names);
    if (byType.contains("grad") || byType.contains("mag")) {
        StringList meg;
        for (const std::string& name : m_info.ch_names) {
            const int k = m_info.channelIndex(name);
            if (m_info.chs[static_cast<std::size_t>(k)].kind == FIFFV_MEG_CH) {
                meg.push_back(name);
            }
        }
        m_selections.emplace_back("MEG", meg);
    }
    for (const auto& [type, label] : {std::pair{"grad", "Gradiometers"}, std::pair{"mag", "Magnetometers"}, std::pair{"eeg", "EEG"}, std::pair{"eog", "EOG"},
                                      std::pair{"ecg", "ECG"}, std::pair{"emg", "EMG"}, std::pair{"stim", "Stimulus"}, std::pair{"misc", "Miscellaneous"}}) {
        if (const auto found = byType.find(type); found != byType.end()) {
            m_selections.emplace_back(label, found->second);
        }
    }
    // The selection file of mne_browse_raw for the system: Vectorview names "MEG 0113", CTF and others by their files
    const bool vectorview = std::ranges::any_of(m_info.ch_names, [](const std::string& name) { return name.starts_with("MEG ") && name.size() == 8; });
    if (!vectorview) {
        return;
    }
    const std::optional<std::vector<ChannelSelection>> groups = ChannelSelectionFile::read_sel(resource_path("general/selectionGroups/mne_browse_raw_vv.sel"));
    if (!groups) {
        return;
    }
    for (const ChannelSelection& group : *groups) {
        const std::string label(trimmed(group.name));
        StringList present;
        for (const std::string& name : group.channels) {
            if (const int k = m_info.channelIndex(name); k >= 0) {
                present.push_back(m_info.ch_names[static_cast<std::size_t>(k)]);
            }
        }
        if (!present.empty() && std::ranges::none_of(m_selections, [&](const auto& s) { return s.first == label; })) {
            m_selections.emplace_back(label, std::move(present));
        }
    }
}

//=============================================================================================================

void BrowseSession::load_layout()
{
    m_layout.clear();
    m_layoutName.clear();
    // MEG from the layout file of the system (Vectorview, as mne_browse_raw), EEG from its electrode positions
    const bool vectorview = std::ranges::any_of(m_info.ch_names, [](const std::string& name) { return name.starts_with("MEG ") && name.size() == 8; });
    if (vectorview) {
        if (const std::optional<Layout> layout = Layout::read(resource_path("general/2DLayouts/Vectorview-all.lout"))) {
            for (const auto& [name, position] : layout->channelPositions()) {
                if (const int k = m_info.channelIndex(name); k >= 0) {
                    m_layout[m_info.ch_names[static_cast<std::size_t>(k)]] = {position.x(), position.y()};
                }
            }
            m_layoutName = "Vectorview-all.lout";
        }
    }
    // An azimuthal equidistant projection of the electrodes about the z axis of the head frame, scaled to the MEG layout
    bool electrodes = false;
    for (const ChannelInfo& ch : m_info.chs) {
        if (ch.kind != FIFFV_EEG_CH) {
            continue;
        }
        const Eigen::Vector3d r = ch.chpos.r0.cast<double>();
        if (r.norm() <= 0.0) {
            continue;
        }
        const double theta = std::acos(std::clamp(r.z() / r.norm(), -1.0, 1.0));
        const double phi = std::atan2(r.y(), r.x());
        const double scale = 90.0 / (std::numbers::pi / 2.0);
        m_layout[ch.ch_name] = {theta * std::cos(phi) * scale, theta * std::sin(phi) * scale};
        electrodes = true;
    }
    if (electrodes) {
        m_layoutName += m_layoutName.empty() ? "electrode positions" : " and electrode positions";
    }
}

//=============================================================================================================

bool BrowseSession::is_open() const noexcept
{
    return m_raw != nullptr;
}

//=============================================================================================================

const std::filesystem::path& BrowseSession::file() const noexcept
{
    return m_file;
}

//=============================================================================================================

const Info& BrowseSession::info() const noexcept
{
    return m_info;
}

//=============================================================================================================

int BrowseSession::first_sample() const noexcept
{
    return m_raw ? m_raw->first_samp : 0;
}

//=============================================================================================================

int BrowseSession::last_sample() const noexcept
{
    return m_raw ? m_raw->last_samp : -1;
}

//=============================================================================================================

int BrowseSession::samples() const noexcept
{
    return static_cast<int>(m_data->cols());
}

//=============================================================================================================

double BrowseSession::sfreq() const noexcept
{
    return m_raw ? static_cast<double>(m_info.sfreq) : 0.0;
}

//=============================================================================================================

const MatrixXd& BrowseSession::data() const noexcept
{
    return *m_data;
}

//=============================================================================================================

MatrixXd BrowseSession::segment(int first, int last) const
{
    return browse_segment(trace_input(), first, last);
}

//=============================================================================================================

BrowseSession::EpochReader BrowseSession::epoch_reader() const
{
    if (!m_filter.applies()) {
        if (!m_epochListener) {
            return {};
        }
        return [this](Index first, const std::vector<int>& rows, Ref<MatrixXd> epoch) {
            const auto part = m_data->middleCols(first, epoch.cols());
            if (epoch.rows() == part.rows()) {
                epoch = part;
            } else {
                epoch = part(rows, Eigen::placeholders::all);
            }
            m_epochListener();
        };
    }
    // Keep one unprojected block for this operation only. Epochs may overlap, span blocks or restart
    // near the beginning when the next named condition is cut.
    return [this, source = FilteredSamples(*m_data, data_channel_picks(m_info, true), sfreq(), m_filter),
            total = m_data->cols(), channels = m_data->rows(), block = MatrixXd{}, offset = Index{0}](
               Index first, const std::vector<int>& rows, Ref<MatrixXd> epoch) mutable {
        for (Index at = 0; at < epoch.cols();) {
            const Index from = first + at;
            if (from < offset || from >= offset + block.cols()) {
                offset = from;
                block.resize(channels, std::min(processing_columns, total - offset));
                source.read(offset, block);
            }
            const Index count = std::min(epoch.cols() - at, offset + block.cols() - from);
            const auto part = block.middleCols(from - offset, count);
            if (epoch.rows() == channels) {
                epoch.middleCols(at, count) = part;
            } else {
                for (Index r = 0; r < epoch.rows(); ++r) {
                    epoch.row(r).segment(at, count) = part.row(rows[static_cast<std::size_t>(r)]);
                }
            }
            at += count;
        }
        if (m_epochListener) {
            m_epochListener();
        }
    };
}

//=============================================================================================================

BrowseTraceInput BrowseSession::trace_input(int bins) const
{
    BrowseTraceInput input;
    if (!is_open() || samples() <= 0) {
        return input;
    }
    input.data = m_data;
    input.first_sample = first_sample();
    input.bins = std::clamp(bins, 1, samples());
    input.sfreq = sfreq();
    if (m_filter.applies()) {
        input.filter = m_filter;
        input.filtered = data_channel_picks(m_info, true);
    }
    if (std::ranges::any_of(m_info.projs, [](const Projection& p) { return p.active; })) {
        // The projector as I - U W: its few projected directions make projecting many samples cheap
        if (!m_projectorRemoval) {
            const auto channels = m_data->rows();
            const BDCSVD<MatrixXd, ComputeThinU | ComputeThinV> svd(MatrixXd(MatrixXd::Identity(channels, channels) - projector()));
            const VectorXd& sigma = svd.singularValues();
            const double tolerance = 1e-12 * std::max(1.0, sigma.size() > 0 ? sigma(0) : 0.0);
            const auto rank = static_cast<Index>((sigma.array() > tolerance).count());
            m_projectorRemoval.emplace(svd.matrixU().leftCols(rank), sigma.head(rank).asDiagonal() * svd.matrixV().leftCols(rank).transpose());
        }
        input.removed_u = m_projectorRemoval->first;
        input.removed_w = m_projectorRemoval->second;
    }
    // Edges and projector descriptions alone cannot identify the taps, phase or actual vectors.
    input.key = std::format("{}|{}|{}", utf8_from_path(m_file), input.bins, m_traceRevision);
    return input;
}

//=============================================================================================================

const BrowseOverview& BrowseSession::overview(int bins)
{
    BrowseTraceInput input = trace_input(bins);
    if (input.key.empty()) {
        m_overview = BrowseOverview{};
        m_overviewKey.clear();
    } else if (input.key != m_overviewKey) {
        std::optional<BrowseOverview> computed = browse_overview(input);
        m_overview = computed ? std::move(*computed) : BrowseOverview{};
        m_overviewKey = std::move(input.key);
    }
    return m_overview;
}

//=============================================================================================================

bool BrowseSession::adopt_overview(BrowseOverview overview, const std::string& key)
{
    if (key.empty() || key != trace_input(overview.bins).key) {
        return false;
    }
    m_overview = std::move(overview);
    m_overviewKey = key;
    return true;
}

//=============================================================================================================

const StringList& BrowseSession::bads() const noexcept
{
    return m_info.bads;
}

//=============================================================================================================

Expected<bool> BrowseSession::set_bad(const std::string& channel, bool bad)
{
    if (m_info.channelIndex(channel) < 0) {
        return fail(ErrorCode::NotFound, "there is no channel {}", channel);
    }
    const std::string name = m_info.ch_names[static_cast<std::size_t>(m_info.channelIndex(channel))];
    const auto found = std::ranges::find(m_info.bads, name);
    if (bad == (found != m_info.bads.end())) {
        return false;
    }
    if (bad) {
        m_info.bads.push_back(name);
    } else {
        m_info.bads.erase(found);
    }
    m_projector.reset();
    m_projectorRemoval.reset();
    changed(Change::Bads);
    return true;
}

//=============================================================================================================

Expected<void> BrowseSession::set_bads(const StringList& bads)
{
    StringList names;
    for (const std::string& bad : bads) {
        const int index = m_info.channelIndex(bad);
        if (index < 0) {
            return fail(ErrorCode::NotFound, "there is no channel {}", bad);
        }
        const std::string& name = m_info.ch_names[static_cast<std::size_t>(index)];
        if (std::ranges::find(names, name) == names.end()) {
            names.push_back(name);
        }
    }
    if (names == m_info.bads) {
        return {};
    }
    m_info.bads = std::move(names);
    m_projector.reset();
    m_projectorRemoval.reset();
    changed(Change::Bads);
    return {};
}

//=============================================================================================================

Expected<void> BrowseSession::write_bads(const std::filesystem::path& path) const
{
    std::ofstream out(path);
    for (const std::string& bad : m_info.bads) {
        out << bad << '\n';
    }
    if (!out) {
        return fail(ErrorCode::Io, "cannot write {}", utf8_from_path(path));
    }
    set_saved({Change::Bads});
    return {};
}

//=============================================================================================================

Expected<void> BrowseSession::apply_bads(const std::filesystem::path& copy) const
{
    if (!is_open()) {
        return fail(ErrorCode::NotFound, "no recording is open");
    }
    if (!iequals(utf8_from_path(m_file.extension()), ".fif")) {
        return fail(ErrorCode::InvalidArgument, "only FIFF files hold bad channels; save {} as FIFF with Save Raw Data", utf8_from_path(m_file.filename()));
    }
    std::error_code error;
    if (!copy.empty()) {
        if (std::filesystem::equivalent(copy, m_file, error)) {
            return fail(ErrorCode::InvalidArgument, "the copy would be the open file itself");
        }
        if (!std::filesystem::copy_file(m_file, copy, std::filesystem::copy_options::overwrite_existing, error)) {
            return fail(ErrorCode::Io, "cannot copy {} to {}: {}", utf8_from_path(m_file), utf8_from_path(copy), error.message());
        }
    }
    Expected<void> written = replace_bad_channels(copy.empty() ? m_file : copy, m_info.bads);
    if (!written) {
        if (!copy.empty()) {
            std::filesystem::remove(copy, error);
        }
        return written;
    }
    set_saved({Change::Bads});
    return {};
}

//=============================================================================================================

Expected<StringList> BrowseSession::read_bads(const std::filesystem::path& path) const
{
    std::ifstream in(path);
    if (!in) {
        return fail(ErrorCode::Io, "cannot read {}", utf8_from_path(path));
    }
    StringList bads;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        if (m_info.channelIndex(line) < 0) {
            return fail(ErrorCode::NotFound, "{} names {}, which is no channel of the recording", utf8_from_path(path), line);
        }
        bads.push_back(line);
    }
    return bads;
}

//=============================================================================================================

const RawFilter& BrowseSession::filter() const noexcept
{
    return m_filter;
}

//=============================================================================================================

Expected<void> BrowseSession::set_filter(const RawFilter& filter)
{
    if (is_open()) {
        if (const std::string problem = raw_filter_problem(sfreq(), filter); !problem.empty()) {
            return fail(ErrorCode::InvalidArgument, "{}", problem);
        }
    }
    RawFilter sorted = filter;
    std::ranges::sort(sorted.notch);
    if (sorted == m_filter) {
        return {};
    }
    m_filter = sorted;
    notify(Change::Filter);
    return {};
}

//=============================================================================================================

const MatrixXi& BrowseSession::events() const noexcept
{
    return m_events;
}

//=============================================================================================================

std::string BrowseSession::default_stim_channel() const
{
    return mne::default_stim_channel(m_info);
}

//=============================================================================================================

Expected<int> BrowseSession::find_events(const std::string& stim_channel)
{
    if (!m_raw) {
        return fail(ErrorCode::NotFound, "no recording is open");
    }
    const std::string channel = stim_channel.empty() ? default_stim_channel() : stim_channel;
    if (channel.empty()) {
        return fail(ErrorCode::NotFound, "{} has no stimulus channel", utf8_from_path(m_file));
    }
    Expected<Events> found = Events::find_events(*m_raw, channel);
    if (!found) {
        return std::unexpected(found.error());
    }
    set_events(found->events);
    return static_cast<int>(m_events.rows());
}

//=============================================================================================================

void BrowseSession::set_events(MatrixXi events)
{
    if (events.cols() != 3) {
        events = MatrixXi(0, 3);
    }
    m_events = sorted_events(events);
    changed(Change::Events);
}

//=============================================================================================================

Expected<int> BrowseSession::add_event(int sample, int id)
{
    if (!is_open() || sample < first_sample() || sample > last_sample()) {
        return fail(ErrorCode::InvalidArgument, "sample {} is not within the recording ({} to {})", sample, first_sample(), last_sample());
    }
    Index at = 0;
    while (at < m_events.rows() && m_events(at, 0) <= sample) {
        ++at;
    }
    MatrixXi events(m_events.rows() + 1, 3);
    events.topRows(at) = m_events.topRows(at);
    events.row(at) << sample, 0, id;
    events.bottomRows(m_events.rows() - at) = m_events.bottomRows(m_events.rows() - at);
    m_events = std::move(events);
    changed(Change::Events);
    return static_cast<int>(at);
}

//=============================================================================================================

Expected<RowVector3i> BrowseSession::remove_event(int index)
{
    if (index < 0 || index >= m_events.rows()) {
        return fail(ErrorCode::InvalidArgument, "there is no event {} ({} events)", index, m_events.rows());
    }
    const RowVector3i removed = m_events.row(index);
    MatrixXi events(m_events.rows() - 1, 3);
    events.topRows(index) = m_events.topRows(index);
    events.bottomRows(m_events.rows() - index - 1) = m_events.bottomRows(m_events.rows() - index - 1);
    m_events = std::move(events);
    changed(Change::Events);
    return removed;
}

//=============================================================================================================

Expected<void> BrowseSession::write_events(const std::filesystem::path& path) const
{
    Expected<void> written = mne::write_events(path, Events(m_events), static_cast<float>(sfreq()));
    if (written) {
        set_saved({Change::Events});
    }
    return written;
}

//=============================================================================================================

Expected<MatrixXi> BrowseSession::read_events(const std::filesystem::path& path) const
{
    Expected<Events> events = mne::read_events(path);
    if (!events) {
        return std::unexpected(events.error());
    }
    return events->events;
}

//=============================================================================================================

const Annotations& BrowseSession::annotations() const noexcept
{
    return m_annotations;
}

//=============================================================================================================

void BrowseSession::set_annotations(Annotations annotations)
{
    m_annotations = std::move(annotations);
    changed(Change::Annotations);
}

//=============================================================================================================

Expected<std::pair<Annotations, std::size_t>> BrowseSession::read_annotations(const std::filesystem::path& path) const
{
    if (!is_open()) {
        return fail(ErrorCode::NotFound, "no recording is open");
    }
    Expected<TimedAnnotations> file = mne::read_annotations(path);
    if (!file) {
        return std::unexpected(file.error());
    }
    if (file->empty()) {
        return fail(ErrorCode::NotFound, "{} holds no annotations", utf8_from_path(path));
    }
    std::size_t omitted = 0;
    Expected<Annotations> placed = annotations_in_recording(*file, m_info, first_sample(), samples(), &omitted);
    if (!placed) {
        return std::unexpected(placed.error());
    }
    if (placed->empty()) {
        return fail(ErrorCode::NotFound, "all {} annotations of {} lie outside the recording{}", file->size(), utf8_from_path(path),
                    file->orig_time ? "; their time origin (orig_time) is not the measurement date of this recording" : "");
    }
    return std::pair{std::move(*placed), omitted};
}

//=============================================================================================================

Expected<void> BrowseSession::write_annotations(const std::filesystem::path& path) const
{
    if (!is_open()) {
        return fail(ErrorCode::NotFound, "no recording is open");
    }
    Expected<void> written = mne::write_annotations(path, annotations_of_recording(m_annotations, m_info, first_sample()));
    if (written) {
        set_saved({Change::Annotations});
    }
    return written;
}

//=============================================================================================================

std::vector<BadSpan> BrowseSession::bad_spans() const
{
    std::vector<BadSpan> spans;
    for (const Annotation& annotation : m_annotations) {
        if (is_bad_description(annotation.description)) {
            spans.push_back(BadSpan{annotation.onset, annotation.onset + annotation.duration, annotation.description});
        }
    }
    return spans;
}

//=============================================================================================================

const std::vector<Projection>& BrowseSession::projectors() const noexcept
{
    return m_info.projs;
}

//=============================================================================================================

Expected<bool> BrowseSession::set_projector(int index, bool on)
{
    if (index < 0 || index >= std::ssize(m_info.projs)) {
        return fail(ErrorCode::InvalidArgument, "there is no projector {} ({} projectors)", index, m_info.projs.size());
    }
    Projection& proj = m_info.projs[static_cast<std::size_t>(index)];
    if (proj.active == on) {
        return false;
    }
    proj.active = on;
    m_projector.reset();
    m_projectorRemoval.reset();
    changed(Change::Projectors);
    return true;
}

//=============================================================================================================

void BrowseSession::set_projectors(std::vector<Projection> projectors)
{
    m_info.projs = std::move(projectors);
    m_projector.reset();
    m_projectorRemoval.reset();
    changed(Change::Projectors);
}

//=============================================================================================================

const MatrixXd& BrowseSession::projector() const
{
    if (!m_projector) {
        m_projector = ssp_projector(m_info);
    }
    return *m_projector;
}

//=============================================================================================================

Expected<std::vector<Projection>> BrowseSession::read_projectors(const std::filesystem::path& path) const
{
    FIFFStream stream(path);
    if (!stream.open()) {
        return fail(ErrorCode::Io, "cannot read {}", utf8_from_path(path));
    }
    std::vector<Projection> projs = stream.read_proj(stream.dirtree());
    stream.close();
    if (projs.empty()) {
        return fail(ErrorCode::NotFound, "{} holds no projectors", utf8_from_path(path));
    }
    for (Projection& proj : projs) {
        proj.active = false;
    }
    return projs;
}

//=============================================================================================================

Expected<void> BrowseSession::write_projectors(const std::filesystem::path& path) const
{
    if (m_info.projs.empty()) {
        return fail(ErrorCode::NotFound, "there are no projectors to write");
    }
    std::vector<Projection> projs = m_info.projs;
    for (Projection& proj : projs) {
        proj.active = false;
    }
    std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(path);
    if (!stream) {
        return fail(ErrorCode::Io, "cannot write {}", utf8_from_path(path));
    }
    stream->write_proj(projs);
    stream->end_file();
    set_saved({Change::Projectors});
    return {};
}

//=============================================================================================================

std::optional<Projection> BrowseSession::eeg_reference_projector() const
{
    // mne.make_eeg_average_ref_proj: ones over the good EEG channels, normalised, named "Average EEG reference"
    StringList names;
    for (int k = 0; k < m_info.nchan; ++k) {
        const ChannelInfo& ch = m_info.chs[static_cast<std::size_t>(k)];
        if (ch.kind == FIFFV_EEG_CH && !m_info.isBad(ch.ch_name)) {
            names.push_back(ch.ch_name);
        }
    }
    if (names.empty()) {
        return std::nullopt;
    }
    const auto n = static_cast<std::int32_t>(names.size());
    NamedMatrix vector(1, n, StringList(), names, MatrixXd::Constant(1, n, 1.0 / std::sqrt(static_cast<double>(n))));
    return Projection(FIFFV_PROJ_ITEM_EEG_AVREF, false, "Average EEG reference", vector);
}

//=============================================================================================================

std::shared_ptr<BrowseSession> BrowseSession::analysis_snapshot() const
{
    auto snapshot = std::make_shared<BrowseSession>();
    snapshot->m_raw = m_raw;
    snapshot->m_data = m_data;
    snapshot->m_file = m_file;
    snapshot->m_info = m_info;
    snapshot->m_filter = m_filter;
    snapshot->m_events = m_events;
    snapshot->m_annotations = m_annotations;
    snapshot->m_epochParameters = m_epochParameters;
    snapshot->m_conditions = m_conditions;
    return snapshot;
}

//=============================================================================================================

void BrowseSession::adopt_analysis(BrowseSession& snapshot, Change result)
{
    if (result == Change::Averages) {
        m_averages = std::move(snapshot.m_averages);
        m_conditions = std::move(snapshot.m_conditions);
        changed(Change::Averages);
    } else if (result == Change::Covariance) {
        m_covariance = std::move(snapshot.m_covariance);
        changed(Change::Covariance);
    } else if (result == Change::Projectors) {
        set_projectors(std::move(snapshot.m_info.projs));
    }
}

//=============================================================================================================

const EpochParameters& BrowseSession::epoch_parameters() const noexcept
{
    return m_epochParameters;
}

//=============================================================================================================

Expected<void> BrowseSession::set_epoch_parameters(const EpochParameters& parameters)
{
    if (const std::string problem = epoch_parameters_problem(parameters); !problem.empty()) {
        return fail(ErrorCode::InvalidArgument, "{}", problem);
    }
    m_epochParameters = parameters;
    notify(Change::Averages);
    return {};
}

//=============================================================================================================

std::string BrowseSession::epoch_parameters_problem(const EpochParameters& parameters) const
{
    if (!(parameters.tmax > parameters.tmin)) {
        return std::format("the epoch must end after it starts: tmax {:g} s is not after tmin {:g} s", parameters.tmax, parameters.tmin);
    }
    for (const auto& [type, limit] : parameters.reject) {
        if (!(limit > 0.0)) {
            return std::format("the rejection limit of {} must be positive", type);
        }
    }
    for (const auto& [type, limit] : parameters.flat) {
        if (!(limit > 0.0)) {
            return std::format("the flatness limit of {} must be positive", type);
        }
    }
    const double rate = is_open() ? sfreq() : 0.0;
    if (rate > 0.0 && (parameters.tmin * rate < std::numeric_limits<int>::min() || parameters.tmax * rate > std::numeric_limits<int>::max() || std::nearbyint(parameters.tmax * rate) - std::nearbyint(parameters.tmin * rate) > last_sample() - first_sample())) {
        return "the epoch window is too large for this recording";
    }
    if (!parameters.baseline) {
        return {};
    }
    // The samples of the epoch, as mne.Epochs takes them: round(tmin sfreq) to round(tmax sfreq)
    const double first = rate > 0.0 ? std::nearbyint(parameters.tmin * rate) / rate : parameters.tmin;
    const double last = rate > 0.0 ? std::nearbyint(parameters.tmax * rate) / rate : parameters.tmax;
    const double step = rate > 0.0 ? 1.0 / rate : 0.0;
    // mne.baseline._check_baseline
    if (!parameters.baseline_min && parameters.baseline_max && *parameters.baseline_max == 0.0 && first == 0.0) {
        return "the baseline from the start of the epoch to 0 s is a single sample when the epoch starts at 0 s; give a baseline start of 0 s if that is meant";
    }
    const double bmin = parameters.baseline_min.value_or(first);
    const double bmax = parameters.baseline_max.value_or(last);
    if (bmin > bmax) {
        return std::format("the baseline must start before it ends: {:g} s is after {:g} s", bmin, bmax);
    }
    if (bmin < first - step || bmax > last + step) {
        return std::format("the baseline [{:g}, {:g}] s is outside of the epoch [{:.4f}, {:.4f}] s; keep it within tmin and tmax", bmin, bmax, first, last);
    }
    if (rate > 0.0) {
        // mne.baseline.rescale averages from the first sample at or after bmin to the last at or before bmax
        const auto firstSample = static_cast<long long>(std::nearbyint(parameters.tmin * rate));
        const auto lastSample = static_cast<long long>(std::nearbyint(parameters.tmax * rate));
        long long from = firstSample;
        while (from <= lastSample && static_cast<double>(from) / rate < bmin) {
            ++from;
        }
        long long to = lastSample;
        while (to >= firstSample && static_cast<double>(to) / rate > bmax) {
            --to;
        }
        if (to < from) {
            return std::format("the baseline [{:g}, {:g}] s holds no sample at {:g} Hz; make it at least one sample long", bmin, bmax, rate);
        }
    }
    return {};
}

//=============================================================================================================

std::string BrowseSession::event_name(int id) const
{
    if (m_conditions) {
        for (const BrowseCondition& condition : *m_conditions) {
            if (condition.event_ids.size() == 1 && condition.event_ids.front() == id) {
                return condition.name;
            }
        }
    }
    if (is_mne_sample(m_info)) {
        for (const auto& [known, name] : mne_sample_event_ids()) {
            if (known == id) {
                return name;
            }
        }
    }
    return std::format("Event {}", id);
}

//=============================================================================================================

std::vector<BrowseCondition> BrowseSession::conditions() const
{
    return m_conditions ? *m_conditions : default_conditions();
}

//=============================================================================================================

std::vector<BrowseCondition> BrowseSession::default_conditions() const
{
    const std::set<int> present = event_ids_of(m_events);
    std::vector<BrowseCondition> conditions;
    if (is_mne_sample(m_info)) {
        for (const auto& [id, name] : mne_sample_event_ids()) {
            if (id <= 4 && present.contains(id)) {
                conditions.push_back(BrowseCondition{name, {id}});
            }
        }
        return conditions;
    }
    for (const int id : present) {
        conditions.push_back(BrowseCondition{event_name(id), {id}});
    }
    return conditions;
}

//=============================================================================================================

const std::optional<std::vector<BrowseCondition>>& BrowseSession::chosen_conditions() const noexcept
{
    return m_conditions;
}

//=============================================================================================================

Expected<void> BrowseSession::check_conditions(const std::vector<BrowseCondition>& conditions) const
{
    if (conditions.empty()) {
        return fail(ErrorCode::InvalidArgument, "no condition to average");
    }
    const std::set<int> present = event_ids_of(m_events);
    std::set<std::string> names;
    std::set<int> taken;
    for (const BrowseCondition& condition : conditions) {
        if (condition.name.empty()) {
            return fail(ErrorCode::InvalidArgument, "a condition needs a name");
        }
        if (!names.insert(condition.name).second) {
            return fail(ErrorCode::InvalidArgument, "two conditions are named '{}'", condition.name);
        }
        if (condition.event_ids.empty()) {
            return fail(ErrorCode::InvalidArgument, "the condition '{}' has no event id", condition.name);
        }
        for (const int id : condition.event_ids) {
            // As mne.Epochs: "No matching events found for <id>"
            if (!present.contains(id)) {
                return fail(ErrorCode::NotFound, "there is no event {} of the condition '{}' to average; the events have the ids {}", id, condition.name, id_list(present));
            }
            if (!taken.insert(id).second) {
                return fail(ErrorCode::InvalidArgument, "event id {} occurs more than once; include it only once in one condition", id);
            }
        }
    }
    return {};
}

//=============================================================================================================

Expected<void> BrowseSession::set_conditions(std::optional<std::vector<BrowseCondition>> conditions)
{
    if (conditions) {
        if (Expected<void> valid = check_conditions(*conditions); !valid) {
            return valid;
        }
    }
    m_conditions = std::move(conditions);
    notify(Change::Averages);
    return {};
}

//=============================================================================================================

Expected<int> BrowseSession::average(const std::vector<BrowseCondition>& conditions)
{
    if (!is_open()) {
        return fail(ErrorCode::NotFound, "no recording is open");
    }
    if (const std::string problem = epoch_parameters_problem(m_epochParameters); !problem.empty()) {
        return fail(ErrorCode::InvalidArgument, "{}", problem);
    }
    if (Expected<void> valid = check_conditions(conditions); !valid) {
        return std::unexpected(valid.error());
    }
    const EpochReader reader = epoch_reader();
    const std::vector<BadSpan> spans = bad_spans();
    std::vector<BrowseAverage> averages;
    for (const BrowseCondition& condition : conditions) {
        // The events of every id of the condition under one id, in the order of the recording, as
        // epochs[[names]] takes them
        MatrixXi events = m_events;
        const int firstId = condition.event_ids.front();
        for (Index i = 0; i < events.rows(); ++i) {
            if (std::ranges::find(condition.event_ids, events(i, 2)) != condition.event_ids.end()) {
                events(i, 2) = firstId;
            }
        }
        const EpochGroup epochs = cut_epochs(*m_data, m_info, first_sample(), events, firstId, m_epochParameters, projector(), spans, false, reader);
        if (epochs.events.empty()) {
            // As mne.Epochs.average(), which refuses empty epochs: say why they were dropped
            std::map<std::string, int> reasons;
            for (const auto& [sample, entry] : epochs.dropped) {
                for (const std::string& reason : entry) {
                    ++reasons[reason];
                }
            }
            std::string why;
            for (const auto& [reason, count] : reasons) {
                why += std::format("{}{} {}", why.empty() ? "" : ", ", reason, count);
            }
            return fail(ErrorCode::NotFound, "every epoch of the condition '{}' was dropped ({}): there is nothing to average", condition.name, why);
        }
        BrowseAverage average;
        average.name = condition.name;
        average.event_ids = condition.event_ids;
        average.events = static_cast<int>(epochs.events.size() + epochs.dropped.size());
        average.dropped = epochs.dropped;
        average.evoked = average_epochs(epochs, m_info, m_epochParameters, condition.name);
        if (m_filter.applies()) {
            average.evoked.info.highpass = static_cast<float>(std::max<double>(m_info.highpass, m_filter.highpass));
            if (m_filter.lowpass > 0.0) {
                average.evoked.info.lowpass = static_cast<float>(std::min<double>(m_info.lowpass, m_filter.lowpass));
            }
        }
        averages.push_back(std::move(average));
    }
    m_averages = std::move(averages);
    changed(Change::Averages);
    return static_cast<int>(m_averages.size());
}

//=============================================================================================================

const std::vector<BrowseAverage>& BrowseSession::averages() const noexcept
{
    return m_averages;
}

//=============================================================================================================

void BrowseSession::set_averages(std::vector<BrowseAverage> averages)
{
    m_averages = std::move(averages);
    notify(Change::Averages);
}

//=============================================================================================================

Expected<void> BrowseSession::write_averages(const std::filesystem::path& path) const
{
    if (m_averages.empty()) {
        return fail(ErrorCode::NotFound, "there are no averages to write");
    }
    EvokedSet set;
    set.info = m_averages.front().evoked.info;
    for (const BrowseAverage& average : m_averages) {
        set.evoked.push_back(average.evoked);
    }
    Expected<void> written = write_evokeds(path, set);
    if (written) {
        set_saved({Change::Averages});
    }
    return written;
}

//=============================================================================================================

Expected<void> BrowseSession::compute_epochs_covariance(const std::vector<int>& event_ids, std::optional<double> tmin, std::optional<double> tmax)
{
    if (!is_open()) {
        return fail(ErrorCode::NotFound, "no recording is open");
    }
    if (const std::string problem = epoch_parameters_problem(m_epochParameters); !problem.empty()) {
        return fail(ErrorCode::InvalidArgument, "{}", problem);
    }
    if (event_ids.empty()) {
        return fail(ErrorCode::InvalidArgument, "no event id to take the epochs of");
    }
    const std::set<int> present = event_ids_of(m_events);
    std::set<int> seen;
    for (const int id : event_ids) {
        if (!seen.insert(id).second) {
            return fail(ErrorCode::InvalidArgument, "event id {} occurs twice; each epoch may contribute only once", id);
        }
        if (!present.contains(id)) {
            return fail(ErrorCode::NotFound, "there is no event {} to take epochs of; the events have the ids {}", id, id_list(present));
        }
    }
    int epochs = 0;
    Expected<Covariance> cov = epochs_covariance(*m_data, m_info, first_sample(), m_events, event_ids, m_epochParameters, projector(), bad_spans(),
                                                 tmin, tmax, nullptr, &epochs, nullptr, epoch_reader());
    if (!cov) {
        return fail(ErrorCode::NotFound, "no good epoch of the events to compute a covariance from ({})", cov.error().what());
    }
    m_covariance = BrowseCovariance{"epochs", epochs, std::move(*cov), event_ids};
    changed(Change::Covariance);
    return {};
}

//=============================================================================================================

Expected<void> BrowseSession::compute_raw_covariance(double tmin,
                                                     std::optional<double> tmax,
                                                     double tstep,
                                                     const std::map<std::string, double>& reject,
                                                     const std::map<std::string, double>& flat)
{
    if (!is_open()) {
        return fail(ErrorCode::NotFound, "no recording is open");
    }
    if (tstep <= 0.0) {
        return fail(ErrorCode::InvalidArgument, "the segment length must be positive");
    }
    int segments = 0;
    Expected<Covariance> cov = raw_covariance(*m_data, m_info, first_sample(), tmin, tmax, tstep, reject, flat, bad_spans(), nullptr, &segments, nullptr, epoch_reader());
    if (!cov) {
        return fail(ErrorCode::NotFound, "no good segment to compute a covariance from ({})", cov.error().what());
    }
    for (Projection& proj : cov->projs) {
        proj.active = false;
    }
    m_covariance = BrowseCovariance{"raw", segments, std::move(*cov), {}};
    changed(Change::Covariance);
    return {};
}

//=============================================================================================================

const std::optional<BrowseCovariance>& BrowseSession::covariance() const noexcept
{
    return m_covariance;
}

//=============================================================================================================

void BrowseSession::set_covariance(std::optional<BrowseCovariance> covariance)
{
    m_covariance = std::move(covariance);
    notify(Change::Covariance);
}

//=============================================================================================================

Expected<void> BrowseSession::write_covariance(const std::filesystem::path& path) const
{
    if (!m_covariance) {
        return fail(ErrorCode::NotFound, "there is no covariance to write");
    }
    Expected<void> written = write_cov(path, m_covariance->covariance);
    if (written) {
        set_saved({Change::Covariance});
    }
    return written;
}

//=============================================================================================================

Expected<int> BrowseSession::compute_projectors(double start,
                                                std::optional<double> stop,
                                                double duration,
                                                int n_grad,
                                                int n_mag,
                                                int n_eeg,
                                                const std::map<std::string, double>& reject,
                                                const std::map<std::string, double>& flat)
{
    if (!is_open()) {
        return fail(ErrorCode::NotFound, "no recording is open");
    }
    if (duration <= 0.0) {
        return fail(ErrorCode::InvalidArgument, "the segment length must be positive");
    }
    std::optional<std::vector<Projection>> projs =
        raw_projectors(*m_data, m_info, first_sample(), start, stop, duration, n_grad, n_mag, n_eeg, reject, flat, bad_spans(), epoch_reader());
    if (!projs) {
        return fail(ErrorCode::NotFound, "no good segment to compute projectors from");
    }
    const int added = static_cast<int>(projs->size());
    for (Projection& proj : *projs) {
        m_info.projs.push_back(std::move(proj));
    }
    m_projector.reset();
    m_projectorRemoval.reset();
    changed(Change::Projectors);
    return added;
}

//=============================================================================================================

Expected<void> BrowseSession::write_raw(const std::filesystem::path& path, bool filtered, bool projected, bool double_precision, bool drop_off,
                                        std::optional<std::pair<int, int>> range) const
{
    if (!is_open()) {
        return fail(ErrorCode::NotFound, "no recording is open");
    }
    // The columns of the data to write
    Index firstColumn = 0;
    Index columns = m_data->cols();
    if (range) {
        if (range->second < range->first || range->first < first_sample() || range->second >= first_sample() + m_data->cols()) {
            return fail(ErrorCode::InvalidArgument, "the span {}..{} is not within the recording", range->first, range->second);
        }
        firstColumn = range->first - first_sample();
        columns = range->second - range->first + 1;
    }
    Info info = m_info;
    if (drop_off) {
        std::erase_if(info.projs, [](const Projection& proj) { return !proj.active; });
    }
    for (Projection& proj : info.projs) {
        proj.active = projected && proj.active;
    }
    // Only an active filter is applied, as the traces show it
    filtered = filtered && m_filter.applies();
    if (filtered) {
        if (m_filter.highpass > 0.0) {
            info.highpass = static_cast<float>(std::max<double>(info.highpass, m_filter.highpass));
        }
        if (m_filter.lowpass > 0.0) {
            info.lowpass = static_cast<float>(std::min<double>(info.lowpass, m_filter.lowpass));
        }
    }
    RowVectorXd cals;
    std::unique_ptr<FIFFStream> stream = FIFFStream::start_writing_raw(path, info, cals, Eigen::MatrixXi(), true, double_precision ? FIFFT_DOUBLE : FIFFT_FLOAT);
    if (!stream) {
        return fail(ErrorCode::Io, "cannot write {}", utf8_from_path(path));
    }
    int first = first_sample() + static_cast<int>(firstColumn);
    stream->write_int(FIFF_FIRST_SAMPLE, &first);

    const FilteredSamples source(*m_data, filtered ? data_channel_picks(m_info, true) : std::vector<int>{}, sfreq(), m_filter);
    const bool applyProjector = projected && std::ranges::any_of(m_info.projs, [](const Projection& p) { return p.active; });
    const RowVectorXd inverse = cals.cwiseInverse();
    constexpr Index kBlock = 2000;
    for (Index from = 0; from < columns; from += processing_columns) {
        const Index width = std::min(processing_columns, columns - from);
        MatrixXd block;
        if (filtered) {
            block.resize(m_data->rows(), width);
            source.read(firstColumn + from, block);
        }
        for (Index at = 0; at < width; at += kBlock) {
            const Index count = std::min(kBlock, width - at);
            const auto part = filtered ? std::as_const(block).middleCols(at, count) : m_data->middleCols(firstColumn + from + at, count);
            MatrixXd buffer;
            if (applyProjector) {
                buffer.noalias() = projector() * part;
                buffer.array().colwise() *= inverse.transpose().array();
            } else {
                buffer = inverse.transpose().asDiagonal() * part;
            }
            if (double_precision) {
                stream->write_double(FIFF_DATA_BUFFER, buffer.data(), static_cast<fiff_int_t>(buffer.size()));
            } else {
                const MatrixXf single = buffer.cast<float>();
                stream->write_float(FIFF_DATA_BUFFER, single.data(), static_cast<fiff_int_t>(single.size()));
            }
        }
    }
    // The annotations as raw.save writes raw.annotations: onsets in acquisition time
    Annotations annotations = m_annotations;
    // A recording has a positive sampling rate; the guard also tells MSVC so (C4723)
    if (const double rate = sfreq(); rate > 0.0) {
        for (Annotation& annotation : annotations) {
            annotation.onset += first_sample() / rate;
        }
        if (range) {
            // As raw.crop, which crops them to [first_time, last_time + 1 / sfreq] of the cropped data
            annotations = annotations.crop(range->first / rate, (range->second + 1) / rate);
        }
    }
    stream->finish_writing_raw(&annotations, info.meas_date);
    set_saved({Change::Bads, Change::Annotations, Change::Projectors});
    return {};
}
