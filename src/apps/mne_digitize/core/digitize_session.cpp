//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of DigitizeSession.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "digitize_session.h"

#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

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

/** How far off the head the simulated stylus hovers over the next point, m. */
constexpr double kHover = 0.015;

JSONArray json_of(const Vector3d& r)
{
    return JSONArray{r.x(), r.y(), r.z()};
}

std::optional<Vector3d> vector_of(const JSONValue& value)
{
    const JSONArray& values = value.to_array();
    if (values.size() != 3 || !values.at(0).is_number() || !values.at(1).is_number() || !values.at(2).is_number()) {
        return std::nullopt;
    }
    return Vector3d(values.at(0).to_double(), values.at(1).to_double(), values.at(2).to_double());
}

/** Whether two digitizations hold the same points, skips, montage and settings. */
bool same(const HeadDigitization& a, const HeadDigitization& b)
{
    const auto point_equal = [](const DigitizationPoint& x, const DigitizationPoint& y) {
        return x.kind == y.kind && x.ident == y.ident && x.label == y.label && x.reference == y.reference;
    };
    const auto& ta = a.thresholds();
    const auto& tb = b.thresholds();
    return std::ranges::equal(a.points(), b.points(), point_equal) && a.skipped() == b.skipped() && a.hpi_count() == b.hpi_count() &&
        a.montage().name == b.montage().name && a.montage().electrodes.size() == b.montage().electrodes.size() && a.next_target().label == b.next_target().label &&
        a.next_target().repeat == b.next_target().repeat && a.verification().has_value() == b.verification().has_value() &&
        (!a.verification() || a.verification()->reference == b.verification()->reference) && ta.fiducial_asymmetry_mm == tb.fiducial_asymmetry_mm &&
        ta.head_shape_mm == tb.head_shape_mm && ta.montage_mm == tb.montage_mm && ta.reference_moved_mm == tb.reference_moved_mm;
}

/** The montage of a file a session took it from: the EEG electrodes of a FIFF file, or those of a digitization loaded (DigitizeSession::load()). */
Expected<DigitizationMontage> montage_of_file(const std::filesystem::path& file)
{
    if (Expected<DigitizationMontage> montage = digitization_montage_from_fif(file)) {
        return montage;
    }
    Expected<HeadDigitization> read = HeadDigitization::read(file);
    if (!read) {
        return std::unexpected(read.error());
    }
    return read->montage();
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DigitizeSession::DigitizeSession()
{
    if (Expected<DigitizationMontage> montage = standard_digitization_montage("colin27_1020")) {
        m_digitization.set_montage(std::move(*montage));
    }
}

//=============================================================================================================

DigitizeSession::~DigitizeSession()
{
    disconnect();
}

//=============================================================================================================

int DigitizeSession::add_listener(Listener listener)
{
    const int handle = m_nextListener++;
    m_listeners[handle] = std::move(listener);
    return handle;
}

//=============================================================================================================

void DigitizeSession::remove_listener(int handle)
{
    m_listeners.erase(handle);
}

//=============================================================================================================

void DigitizeSession::notify(Change change)
{
    if (change == Change::Points) {
        ++m_revision;
    }
    // A listener may remove itself
    const std::map<int, Listener> listeners = m_listeners;
    for (const auto& [handle, listener] : listeners) {
        if (listener) {
            listener(change);
        }
    }
}

//=============================================================================================================

void DigitizeSession::set_digitization(const HeadDigitization& digitization)
{
    m_digitization = digitization;
    hover();
    notify(Change::Points);
}

//=============================================================================================================

Expected<void> DigitizeSession::edit(const std::string& command, const std::string& label, const std::function<Expected<void>(HeadDigitization&)>& change)
{
    HeadDigitization next = m_digitization;
    if (Expected<void> done = change(next); !done) {
        return done;
    }
    if (same(next, m_digitization)) {
        return {};
    }
    const HeadDigitization before = std::exchange(m_digitization, std::move(next));
    if (m_history && m_changes == 0) {
        m_history(command, label, before, m_digitization);
    }
    hover();
    notify(Change::Points);
    return {};
}

//=============================================================================================================

void DigitizeSession::begin_changes(const std::string& command, const std::string& label)
{
    if (m_changes++ == 0) {
        m_changesCommand = command;
        m_changesLabel = label;
        m_changesBefore = m_digitization;
    }
}

//=============================================================================================================

void DigitizeSession::end_changes()
{
    if (m_changes == 0 || --m_changes > 0) {
        return;
    }
    if (m_changesBefore && m_history && !same(*m_changesBefore, m_digitization)) {
        m_history(m_changesCommand, m_changesLabel, *m_changesBefore, m_digitization);
    }
    m_changesBefore.reset();
}

//=============================================================================================================

std::string DigitizeSession::montage_source() const
{
    const auto file = m_montageFiles.find(m_digitization.montage().name);
    return file == m_montageFiles.end() ? m_digitization.montage().name : file->second;
}

//=============================================================================================================

Expected<void> DigitizeSession::set_montage(const std::string& montage, const std::filesystem::path& file)
{
    DigitizationMontage next;
    if (!file.empty()) {
        Expected<DigitizationMontage> read = digitization_montage_from_fif(file);
        if (!read) {
            return std::unexpected(read.error());
        }
        next = std::move(*read);
        m_montageFiles[next.name] = utf8_from_path(file);
    } else if (montage == "none") {
        next.name = "none";
    } else {
        Expected<DigitizationMontage> standard = standard_digitization_montage(montage);
        if (!standard) {
            return std::unexpected(standard.error());
        }
        next = std::move(*standard);
    }
    const std::string label = std::format("Use the montage {}", next.name);
    return edit("digitize.montage", label, [&next](HeadDigitization& digitization) -> Expected<void> {
        digitization.set_montage(std::move(next));
        return {};
    });
}

//=============================================================================================================

Expected<void> DigitizeSession::load(const std::filesystem::path& file)
{
    Expected<HeadDigitization> read = HeadDigitization::read(file);
    if (!read) {
        return std::unexpected(read.error());
    }
    read->set_thresholds(m_digitization.thresholds());
    const std::string name = read->montage().name;
    Expected<void> done = edit("digitize.load", std::format("Use the digitization of {}", name), [&read](HeadDigitization& digitization) -> Expected<void> {
        digitization = std::move(*read);
        return {};
    });
    if (done) {
        m_montageFiles[name] = utf8_from_path(file);
    }
    return done;
}

//=============================================================================================================

Expected<std::string> DigitizeSession::connect_simulated(const std::filesystem::path& head, std::uint64_t seed)
{
    DigPointSet points;
    std::string name;
    if (head.empty()) {
        if (!m_digitization.montage().fiducials) {
            return fail(ErrorCode::InvalidArgument, "the montage {} has no positions to make a simulated head of", m_digitization.montage().name);
        }
        Expected<DigPointSet> made = template_head_points(m_digitization.montage());
        if (!made) {
            return std::unexpected(made.error());
        }
        points = std::move(*made);
        name = std::format("the {} head", m_digitization.montage().name);
    } else {
        Expected<DigPointSet> read = read_dig_fif(head);
        if (!read) {
            return std::unexpected(read.error());
        }
        points = std::move(*read);
        name = utf8_from_path(head.filename());
    }
    // A head that cannot be digitized leaves the digitizer connected as it is
    auto simulated = std::make_unique<SimulatedDigitizer>(std::move(points), seed);
    if (simulated->head().empty()) {
        return fail(ErrorCode::InvalidArgument, "{} holds no digitization in head coordinates", name);
    }
    disconnect();
    m_simulated = std::move(simulated);
    m_simulatedHead = head.empty() ? std::string() : utf8_from_path(head);
    m_description = std::format("Simulated digitizer around {} (seed {})", name, seed);
    hover();
    notify(Change::Device);
    return m_description;
}

//=============================================================================================================

Expected<std::string> DigitizeSession::connect_polhemus(const std::string& port)
{
    std::string chosen = port;
    if (chosen.empty()) {
        const std::vector<std::string> ports = PolhemusDigitizer::available_ports();
        if (ports.empty()) {
            return fail(ErrorCode::NotFound, "no serial port with a Polhemus Fastrak was found");
        }
        chosen = ports.front();
    }
    // A Fastrak is one device on its port: one connected is closed first; a simulated digitizer stays connected until
    // the Fastrak answers
    if (m_polhemus) {
        disconnect();
    }
    auto digitizer = std::make_unique<PolhemusDigitizer>();
    std::string why;
    PolhemusDigitizer::Listener listener;
    listener.error_occurred = [&why](const std::string& message) {
        why = message;
    };
    digitizer->set_listener(listener);
    if (!digitizer->open(chosen)) {
        return fail(ErrorCode::Io, "the Polhemus Fastrak on {} does not answer: {}", chosen, why);
    }
    disconnect();
    // Station 1 is the stylus, station 2 the head reference sensor; a button press is reported for each
    listener.error_occurred = nullptr;
    listener.point_received = [this](int station, const std::array<float, 3>& position, const std::array<float, 4>& orientation) {
        if (station == 1) {
            m_stationStylus = Vector3d(position[0], position[1], position[2]);
        } else if (station == 2) {
            StylusSample reference;
            reference.reference = Vector3d(position[0], position[1], position[2]);
            reference.reference_orientation = Quaterniond(orientation[0], orientation[1], orientation[2], orientation[3]);
            m_stationReference = reference;
        }
        if (m_stationStylus && m_stationReference) {
            StylusSample sample = *m_stationReference;
            sample.stylus = *m_stationStylus;
            m_stylus = sample;
        }
    };
    listener.pen_button_pressed = [this](int station, const std::array<float, 3>& position, const std::array<float, 4>& orientation) {
        if (station == 1) {
            StylusSample sample;
            sample.stylus = Vector3d(position[0], position[1], position[2]);
            sample.reference = Vector3d::Constant(std::nan(""));
            m_pressed.push_back(sample);
        } else if (station == 2 && !m_pressed.empty() && !m_pressed.back().reference.allFinite()) {
            m_pressed.back().reference = Vector3d(position[0], position[1], position[2]);
            m_pressed.back().reference_orientation = Quaterniond(orientation[0], orientation[1], orientation[2], orientation[3]);
        }
    };
    digitizer->set_listener(listener);
    m_polhemus = std::move(digitizer);
    m_description = std::format("Polhemus Fastrak on {}", chosen);
    notify(Change::Device);
    return m_description;
}

//=============================================================================================================

void DigitizeSession::disconnect()
{
    const bool connected = m_simulated || m_polhemus;
    if (m_polhemus) {
        m_polhemus->close();
        m_polhemus.reset();
    }
    m_simulated.reset();
    m_simulatedHead.clear();
    m_description.clear();
    m_stylus.reset();
    m_stationStylus.reset();
    m_stationReference.reset();
    m_pressed.clear();
    if (connected) {
        notify(Change::Device);
    }
}

//=============================================================================================================

std::string DigitizeSession::device() const
{
    if (m_simulated) {
        return "simulated";
    }
    return m_polhemus ? "polhemus" : m_mirroredDevice;
}

//=============================================================================================================

void DigitizeSession::poll()
{
    if (!m_polhemus) {
        return;
    }
    const std::optional<StylusSample> before = m_stylus;
    m_polhemus->poll();
    if (!m_polhemus->is_connected()) {
        disconnect();
        return;
    }
    // Each press of the stylus button takes the next point
    std::vector<StylusSample> pressed = std::exchange(m_pressed, {});
    for (const StylusSample& sample : pressed) {
        const DigitizationTarget target = m_digitization.next_target();
        static_cast<void>(edit("digitize.take", std::format("Take {}", target.label), [&sample](HeadDigitization& digitization) -> Expected<void> {
            Expected<std::size_t> taken = digitization.take(sample);
            if (!taken) {
                return std::unexpected(taken.error());
            }
            return {};
        }));
    }
    if (m_stylus && (!before || before->stylus != m_stylus->stylus)) {
        notify(Change::Stylus);
    }
}

//=============================================================================================================

Expected<void> DigitizeSession::move_simulated_head(const Isometry3d& motion, const Vector3d& slip)
{
    if (!m_simulated) {
        return fail(ErrorCode::InvalidArgument, "no simulated digitizer is connected");
    }
    m_simulated->move_head(motion);
    m_simulated->slip_reference(slip);
    hover();
    return {};
}

//=============================================================================================================

void DigitizeSession::hover()
{
    // The simulated stylus waits a little off the head over the next point
    if (!m_simulated) {
        return;
    }
    const DigitizationTarget target = m_digitization.next_target();
    if (Expected<StylusSample> sample = m_simulated->hover(target.kind, target.ident, kHover)) {
        m_stylus = *sample;
        notify(Change::Stylus);
    }
}

//=============================================================================================================

std::optional<Vector3d> DigitizeSession::stylus_head() const
{
    const std::optional<Matrix4d> transform = m_digitization.reference_to_head();
    if (!m_stylus || !transform || !m_stylus->valid()) {
        return std::nullopt;
    }
    return (*transform * m_stylus->stylus_in_reference().homogeneous()).head<3>();
}

//=============================================================================================================

Expected<std::size_t> DigitizeSession::take()
{
    const DigitizationTarget target = m_digitization.next_target();
    StylusSample sample;
    if (m_simulated) {
        Expected<StylusSample> touched = m_simulated->touch(target.kind, target.ident);
        if (!touched) {
            return fail(ErrorCode::NotFound, "the simulated head has no point {} to touch", target.label);
        }
        sample = *touched;
    } else if (m_polhemus) {
        if (!m_stylus) {
            return fail(ErrorCode::NotFound, "the Polhemus Fastrak has sent no position of the stylus and the head reference sensor yet");
        }
        sample = *m_stylus;
    } else {
        return fail(ErrorCode::InvalidArgument, "no digitizer is connected");
    }
    std::size_t index = 0;
    Expected<void> done = edit("digitize.take", std::format("Take {}", target.label), [&](HeadDigitization& digitization) -> Expected<void> {
        Expected<std::size_t> taken = digitization.take(sample);
        if (!taken) {
            return std::unexpected(taken.error());
        }
        index = *taken;
        return {};
    });
    if (!done) {
        return std::unexpected(done.error());
    }
    return index;
}

//=============================================================================================================

Expected<DigitizationVerification> DigitizeSession::verify(const std::string& label)
{
    StylusSample sample;
    if (m_simulated) {
        const std::optional<std::size_t> index = m_digitization.find(label);
        const int ident = index ? m_digitization.points()[*index].ident : 0;
        Expected<StylusSample> touched = m_simulated->touch(FIFFV_POINT_CARDINAL, ident);
        if (!touched) {
            return fail(ErrorCode::NotFound, "no fiducial {} is taken to check the head reference sensor against", label);
        }
        sample = *touched;
    } else if (m_polhemus && m_stylus) {
        sample = *m_stylus;
    } else {
        return fail(ErrorCode::InvalidArgument, "no digitizer is connected");
    }
    std::optional<DigitizationVerification> result;
    Expected<void> done = edit("digitize.verify", std::format("Check the head reference sensor at the {}", label), [&](HeadDigitization& digitization) -> Expected<void> {
        Expected<DigitizationVerification> verified = digitization.verify(label, sample);
        if (!verified) {
            return std::unexpected(verified.error());
        }
        result = *verified;
        return {};
    });
    if (!done) {
        return std::unexpected(done.error());
    }
    return *result;
}

//=============================================================================================================

Expected<void> DigitizeSession::set_surface(const std::filesystem::path& surface, const std::filesystem::path& trans)
{
    Expected<DigitizeHeadSurface> next = surface.empty() ? fsaverage_head_surface() : subject_head_surface(surface, trans);
    if (!next) {
        return std::unexpected(next.error());
    }
    m_surface = std::move(*next);
    m_surfaceTried = true;
    notify(Change::Surface);
    return {};
}

//=============================================================================================================

void DigitizeSession::ensure_surface()
{
    if (m_surface || m_surfaceTried) {
        return;
    }
    m_surfaceTried = true;
    if (Expected<DigitizeHeadSurface> surface = fsaverage_head_surface()) {
        m_surface = std::move(*surface);
        notify(Change::Surface);
    }
}

//=============================================================================================================

Expected<void> DigitizeSession::set_view(const std::string& direction)
{
    if (direction != "front" && direction != "left" && direction != "right" && direction != "top" && direction != "back") {
        return fail(ErrorCode::InvalidArgument, "the head is seen from the front, left, right, top or back, not from {}", direction);
    }
    m_view = direction;
    notify(Change::View);
    return {};
}

//=============================================================================================================

std::optional<Vector3d> DigitizeSession::expected_position(const DigitizationTarget& target) const
{
    if (target.kind == FIFFV_POINT_EEG) {
        const auto electrode = std::ranges::find(m_digitization.montage().electrodes, target.label, &DigitizationElectrode::name);
        if (electrode == m_digitization.montage().electrodes.end()) {
            return std::nullopt;
        }
        if (std::optional<Vector3d> scaled = m_digitization.montage_position(*electrode)) {
            return scaled;
        }
        // Before the fiducials: the montage's place on the template
        return electrode->head_position;
    }
    if (target.kind == FIFFV_POINT_CARDINAL && m_surface && m_surface->is_template && target.ident >= 1 && target.ident <= 3) {
        if (const std::optional<std::size_t> taken = m_digitization.find(target.label)) {
            return m_digitization.head_position(m_digitization.points()[*taken]);
        }
        return m_surface->fiducials.at(static_cast<std::size_t>(target.ident - 1));
    }
    return std::nullopt;
}

//=============================================================================================================

void DigitizeSession::note_saved(const std::vector<std::filesystem::path>& files)
{
    m_saved = files;
    notify(Change::Saved);
}

//=============================================================================================================

JSONObject DigitizeSession::to_json() const
{
    JSONArray points;
    for (const DigitizationPoint& point : m_digitization.points()) {
        points.append(JSONObject{{"kind", point.kind}, {"ident", point.ident}, {"label", point.label}, {"reference", json_of(point.reference)}});
    }
    const DigitizationThresholds& thresholds = m_digitization.thresholds();
    JSONObject section{{"montage", montage_source()},
                       {"hpi_coils", m_digitization.hpi_count()},
                       {"thresholds",
                        JSONObject{{"fiducial_asymmetry_mm", thresholds.fiducial_asymmetry_mm},
                                   {"head_shape_mm", thresholds.head_shape_mm},
                                   {"montage_mm", thresholds.montage_mm},
                                   {"reference_moved_mm", thresholds.reference_moved_mm}}},
                       {"points", points},
                       {"skipped", JSONArray::from_string_list(m_digitization.skipped())},
                       {"next", m_digitization.next_target().label},
                       {"in_head_coordinates", m_digitization.in_head_coordinates()}};
    if (const std::optional<DigitizationVerification>& verification = m_digitization.verification()) {
        section.insert("verification", JSONObject{{"label", verification->label}, {"reference", json_of(verification->reference)}});
    }
    return section;
}

//=============================================================================================================

Expected<void> DigitizeSession::from_json(const JSONObject& section)
{
    HeadDigitization next = m_digitization;
    const std::string source = section["montage"].to_std_string();
    if (!source.empty() && source != montage_source()) {
        const bool standard = is_standard_digitization_montage(source);
        Expected<DigitizationMontage> montage = source == "none" ? Expected<DigitizationMontage>(DigitizationMontage{"none", {}, std::nullopt})
            : standard                                           ? standard_digitization_montage(source)
                                                                 : montage_of_file(path_from_utf8(source));
        if (!montage) {
            return std::unexpected(montage.error());
        }
        if (!standard) {
            m_montageFiles[montage->name] = source;
        }
        next.set_montage(std::move(*montage));
    }
    if (section.contains("hpi_coils")) {
        if (Expected<void> coils = next.set_hpi_count(section["hpi_coils"].to_int()); !coils) {
            return coils;
        }
    }
    const JSONObject thresholds = section["thresholds"].to_object();
    DigitizationThresholds read = next.thresholds();
    read.fiducial_asymmetry_mm = thresholds["fiducial_asymmetry_mm"].to_double(read.fiducial_asymmetry_mm);
    read.head_shape_mm = thresholds["head_shape_mm"].to_double(read.head_shape_mm);
    read.montage_mm = thresholds["montage_mm"].to_double(read.montage_mm);
    read.reference_moved_mm = thresholds["reference_moved_mm"].to_double(read.reference_moved_mm);
    next.set_thresholds(read);
    std::vector<DigitizationPoint> points;
    for (const JSONValue& value : section["points"].to_array()) {
        const JSONObject point = value.to_object();
        const std::optional<Vector3d> reference = vector_of(point["reference"]);
        if (!reference) {
            return fail(ErrorCode::Format, "the point {} of the session has no position", point["label"].to_std_string());
        }
        points.push_back(DigitizationPoint{point["kind"].to_int(), point["ident"].to_int(), point["label"].to_std_string(), *reference});
    }
    if (Expected<void> restored = next.restore(std::move(points), section["skipped"].to_array().to_string_list(), section["in_head_coordinates"].to_bool()); !restored) {
        return restored;
    }
    // A point to take again, or out of order, and the fiducial taken again to check the reference sensor
    if (const std::string label = section["next"].to_std_string(); !label.empty() && label != next.next_target().label) {
        static_cast<void>(next.repeat(label));
    }
    const JSONObject verification = section["verification"].to_object();
    if (const std::optional<Vector3d> reference = vector_of(verification["reference"])) {
        StylusSample sample;
        sample.stylus = *reference;
        static_cast<void>(next.verify(verification["label"].to_std_string(), sample));
    }
    set_digitization(next);
    return {};
}

//=============================================================================================================

JSONObject DigitizeSession::mirror_json(std::uint64_t since) const
{
    JSONObject state{{"revision", static_cast<std::int64_t>(m_revision)}, {"device", device()}, {"description", m_description}, {"view", m_view}};
    if (since == 0 || since != m_revision) {
        state.insert("digitization", to_json());
    }
    if (m_stylus && m_stylus->valid()) {
        state.insert("stylus", json_of(m_stylus->stylus_in_reference()));
    }
    return state;
}

//=============================================================================================================

Expected<void> DigitizeSession::mirror(const JSONObject& state)
{
    if (state.contains("digitization")) {
        if (Expected<void> read = from_json(state["digitization"].to_object()); !read) {
            return read;
        }
    }
    const std::string device = state["device"].to_std_string();
    const std::string description = state["description"].to_std_string();
    if (device != m_mirroredDevice || description != m_description) {
        m_mirroredDevice = device;
        m_description = description;
        notify(Change::Device);
    }
    if (const std::string view = state["view"].to_std_string(); !view.empty() && view != m_view) {
        static_cast<void>(set_view(view));
    }
    std::optional<StylusSample> stylus;
    if (const std::optional<Vector3d> tip = vector_of(state["stylus"])) {
        // The tip in the frame of the head reference sensor: the sensor at the origin, unturned
        StylusSample sample;
        sample.stylus = *tip;
        stylus = sample;
    }
    const bool moved = stylus.has_value() != m_stylus.has_value() || (stylus && stylus->stylus != m_stylus->stylus);
    m_stylus = stylus;
    if (moved) {
        notify(Change::Stylus);
    }
    m_revision = static_cast<std::uint64_t>(state["revision"].to_integer(static_cast<std::int64_t>(m_revision)));
    return {};
}
