//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_digitize_core.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Qt-free core of MNE Digitize (T25.1, T25.2): the standard montages in their head frame against
 *           MNE-Python, montages of a FIFF digitization, the simulated head of a montage, the head surfaces, and the
 *           digitize.* commands on a registry - a digitization of the MNE sample subject through the commands with
 *           every change reported for undo, structured errors with hints, saving, the reference check and the
 *           session document.
 *
 *           Reference values are generated with MNE-Python 1.13 (mne.channels.make_standard_montage with
 *           transform_to_head, mne.channels.read_dig_fif) by
 *           src/tests/test_acq_fiff_head_digitization/data/make_digitize_oracle.py.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <digitize_commands.h>
#include <digitize_session.h>
#include <digitize_templates.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/constants.h>
#include <mne/core/dig_point.h>
#include <mne/core/dig_point_set.h>
#include <mne/engine/command_registry.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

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

std::filesystem::path sample_dir()
{
    return resource_path("data") / "MNE-sample-data";
}

std::filesystem::path sample_raw()
{
    return sample_dir() / "MEG" / "sample" / "sample_audvis_raw.fif";
}

JSONObject read_oracle()
{
    const Expected<std::string> text = read_text_file(std::filesystem::path(ORACLE_DIR) / "digitize_oracle.json");
    return text ? JSONDocument::from_json(*text).object() : JSONObject();
}

Vector3d vector_of(const JSONValue& value)
{
    const JSONArray& values = value.to_array();
    return {values.at(0).to_double(), values.at(1).to_double(), values.at(2).to_double()};
}

/** A history that keeps what it is told. */
struct Recorded
{
    std::string command;
    std::string label;
    HeadDigitization before;
    HeadDigitization after;
};

} // namespace

//=============================================================================================================
/**
 * @brief Tests of the core of MNE Digitize.
 */
class TestDigitizeCore
{
public:
    void initTestCase()
    {
        m_oracle = read_oracle();
        MNE_VERIFY2(!m_oracle.empty(), "the oracle of test_acq_fiff_head_digitization is missing");
    }

    //=========================================================================================================

    void standardMontageEqualsMnePython()
    {
        const Expected<DigitizationMontage> montage = standard_digitization_montage("colin27_1020");
        MNE_VERIFY(montage.has_value());
        const JSONObject want = m_oracle["colin27_1020"].to_object();
        const std::vector<std::string> names = want["ch_names"].to_array().to_string_list();
        MNE_COMPARE(montage->electrodes.size(), names.size());
        double worst = 0.0;
        for (std::size_t i = 0; i < names.size(); ++i) {
            MNE_COMPARE(montage->electrodes[i].name, names[i]);
            MNE_VERIFY(montage->electrodes[i].head_position.has_value());
            worst = std::max(worst, (*montage->electrodes[i].head_position - vector_of(want["head"].to_array().at(i))).norm());
        }
        for (std::size_t f = 0; f < 3; ++f) {
            worst = std::max(worst, (montage->fiducials->at(f) - vector_of(want["fiducials"].to_array().at(f))).norm());
        }
        std::printf("colin27_1020 in its head frame: largest difference from MNE-Python %.3g m\n", worst);
        MNE_VERIFY(worst < 1e-6);
        MNE_VERIFY(!standard_digitization_montage("standard_9999").has_value());
        MNE_VERIFY(standard_digitization_montage("colin27_1005")->electrodes.size() > 300);
    }

    //=========================================================================================================

    void montageOfAFiffDigitization()
    {
        if (!std::filesystem::exists(sample_raw())) {
            MNE_SKIP("the MNE sample data is not there");
        }
        const Expected<DigitizationMontage> montage = digitization_montage_from_fif(sample_raw());
        MNE_VERIFY(montage.has_value());
        MNE_COMPARE(montage->electrodes.size(), std::size_t(61));
        MNE_COMPARE(montage->electrodes.front().ident, 0);
        const std::vector<std::string> names = m_oracle["sample"].to_object()["ch_names"].to_array().to_string_list();
        MNE_COMPARE(montage->electrodes.size(), names.size());
        for (std::size_t i = 0; i < names.size(); ++i) {
            MNE_COMPARE(montage->electrodes[i].name, names[i]);
        }
        MNE_VERIFY(!digitization_montage_from_fif(sample_dir() / "missing.fif").has_value());
    }

    //=========================================================================================================

    void simulatedHeadOfTheMontage()
    {
        // Without a file the simulated stylus touches a head made of the montage: no check finds anything on it
        DigitizeSession session;
        MNE_COMPARE(session.montage_source(), std::string("colin27_1020"));
        MNE_VERIFY(session.connect_simulated({}, 3).has_value());
        MNE_COMPARE(session.device(), std::string("simulated"));
        MNE_VERIFY(session.stylus().has_value());
        while (!session.digitization().complete() || session.digitization().count(FIFFV_POINT_EXTRA) < 5) {
            MNE_VERIFY(session.take().has_value());
        }
        MNE_COMPARE(session.digitization().count(FIFFV_POINT_EEG), 94);
        MNE_COMPARE(session.digitization().count(FIFFV_POINT_HPI), 4);
        MNE_VERIFY(session.digitization().warnings().empty());
        for (const DigitizationDistances& distance : session.digitization().distances()) {
            MNE_VERIFY(distance.montage_mm.value_or(0.0) < 1e-3);
        }
        // The stylus hovers 15 mm off the head over the next point
        const std::optional<Eigen::Vector3d> stylus = session.stylus_head();
        MNE_VERIFY(stylus.has_value());
        MNE_VERIFY(stylus->norm() > 0.05);

        // The montage none: no electrodes, and no simulated head can be made of it
        MNE_VERIFY(session.set_montage("none").has_value());
        MNE_COMPARE(session.digitization().montage().electrodes.size(), std::size_t(0));
        MNE_COMPARE(session.digitization().count(FIFFV_POINT_EEG), 0);
        MNE_VERIFY(!session.connect_simulated({}, 3).has_value());
        // A digitizer that cannot be connected leaves the one connected as it is
        MNE_COMPARE(session.device(), std::string("simulated"));
        MNE_VERIFY(!session.connect_polhemus("/no/such/serial-port").has_value());
        MNE_COMPARE(session.device(), std::string("simulated"));
        MNE_VERIFY(!session.set_montage("standard_9999").has_value());
        session.disconnect();
        MNE_VERIFY(session.device().empty());
        MNE_VERIFY(!session.take().has_value());
    }

    //=========================================================================================================

    void mirroredTemplateKeepsFiducialAlignment()
    {
        DigitizeSession service;
        MNE_VERIFY(service.connect_simulated({}, 1).has_value());
        for (int i = 0; i < 131; ++i) {
            MNE_VERIFY(service.take().has_value());
        }
        DigitizeSession mirror;
        mirror.ensure_surface();
        MNE_VERIFY(mirror.surface().has_value());
        MNE_VERIFY(mirror.mirror(service.mirror_json()).has_value());
        const HeadDigitization& measured = mirror.digitization();
        const DigitizeHeadSurface& scalp = *mirror.surface();
        const Vector3d scale = scalp.scale_to(measured);
        const DigPointSet points = measured.dig();
        MNE_COMPARE(points.size(), std::size_t(131));
        for (std::size_t i = 0; i < 3; ++i) {
            MNE_COMPARE(points[i].coord_frame, FIFFV_COORD_HEAD);
            const Vector3d landmark(points[i].r[0], points[i].r[1], points[i].r[2]);
            MNE_VERIFY((scalp.fiducials[i].cwiseProduct(scale) - landmark).norm() < 1e-6);
        }
        // MNE-Python 1.13.2: apply_trans(get_ras_to_neuromag_trans(nasion, lpa, rpa), read_bem_surfaces(...)[0]['rr'])
        // with the packaged fsaverage MRI fiducials, then a height-only closest-point fit to the 128 other points.
        const MatrixX3f placed = scalp.head_vertices(measured);
        MNE_VERIFY(placed.rows() > 1033);
        MNE_VERIFY((placed.row(1033).transpose().cast<double>() * 1000.0 - Vector3d(1.070, 124.633, -39.224)).norm() < 0.01);
        MNE_VERIFY((placed.row(940).transpose().cast<double>() * 1000.0 - Vector3d(-8.025, 4.019, 140.925)).norm() < 0.01);
    }

    //=========================================================================================================

    void headSurfaces()
    {
        const Expected<DigitizeHeadSurface> fsaverage = fsaverage_head_surface();
        MNE_VERIFY(fsaverage.has_value());
        MNE_VERIFY(fsaverage->is_template);
        MNE_VERIFY(fsaverage->vertices.rows() > 1000);
        // The fiducials of fsaverage in their own head frame lie on the axes, as get_ras_to_neuromag_trans puts them,
        // and are those of the montage colin27_1020: the two share the frame
        MNE_VERIFY(std::abs(fsaverage->fiducials[0].y()) < 1e-9 && std::abs(fsaverage->fiducials[1].x()) < 1e-9);
        const Expected<DigitizationMontage> montage = standard_digitization_montage("colin27_1020");
        for (std::size_t f = 0; f < 3; ++f) {
            MNE_VERIFY((montage->fiducials->at(f) - fsaverage->fiducials.at(f)).norm() < 1e-3);
        }

        // Without fiducials the template is not scaled; with those of a head 10 % wider it is
        HeadDigitization digitization;
        MNE_VERIFY(fsaverage->scale_to(digitization).isApprox(Vector3d::Ones()));
        DigPointSet head;
        for (int f = 0; f < 3; ++f) {
            DigPoint point;
            point.kind = FIFFV_POINT_CARDINAL;
            point.ident = f + 1;
            const Vector3d r = fsaverage->fiducials.at(static_cast<std::size_t>(f)).cwiseProduct(Vector3d(1.1, 1.0, 1.0));
            point.r[0] = static_cast<float>(r.x());
            point.r[1] = static_cast<float>(r.y());
            point.r[2] = static_cast<float>(r.z());
            point.coord_frame = FIFFV_COORD_HEAD;
            head.push_back(point);
        }
        const SimulatedDigitizer digitizer(head, 5);
        for (int f = 1; f <= 3; ++f) {
            MNE_VERIFY(digitization.take(*digitizer.touch(FIFFV_POINT_CARDINAL, f)).has_value());
        }
        const Vector3d scale = fsaverage->scale_to(digitization);
        MNE_VERIFY(std::abs(scale.x() - 1.1) < 1e-4 && std::abs(scale.y() - 1.0) < 1e-4 && std::abs(scale.z() - 1.05) < 1e-4);
        MNE_COMPARE(fsaverage->head_vertices(digitization).rows(), fsaverage->vertices.rows());

        // The subject's scalp in the head frame of the recording, not scaled
        const std::filesystem::path scalp = sample_dir() / "subjects" / "sample" / "bem" / "sample-head.fif";
        if (!std::filesystem::exists(scalp)) {
            MNE_SKIP("the MNE sample data is not there");
        }
        const Expected<DigitizeHeadSurface> subject = subject_head_surface(scalp, sample_dir() / "MEG" / "sample" / "sample_audvis_raw-trans.fif");
        MNE_VERIFY(subject.has_value());
        MNE_VERIFY(!subject->is_template);
        MNE_VERIFY(subject->scale_to(digitization).isApprox(Vector3d::Ones()));
        // The scalp around the origin of the head frame: the ears about 7 cm to each side, the vertex above
        const MatrixX3f vertices = subject->head_vertices(digitization);
        MNE_VERIFY(vertices.col(0).maxCoeff() > 0.07F && vertices.col(0).minCoeff() < -0.07F && vertices.col(2).maxCoeff() > 0.08F);
        MNE_VERIFY(!subject_head_surface(sample_dir() / "missing-head.fif", sample_dir() / "missing-trans.fif").has_value());
    }

    //=========================================================================================================

    void commandsDigitizeTheSample()
    {
        if (!std::filesystem::exists(sample_raw())) {
            MNE_SKIP("the MNE sample data is not there");
        }
        DigitizeSession session;
        std::vector<Recorded> history;
        session.set_history([&history](const std::string& command, const std::string& label, const HeadDigitization& before, const HeadDigitization& after) {
            history.push_back(Recorded{command, label, before, after});
        });
        CommandRegistry registry;
        MNE_VERIFY(add_digitize_commands(registry, session).has_value());
        MNE_COMPARE(registry.list("digitize.").size(), std::size_t(21));

        // Without a digitizer the points cannot be taken
        MNE_VERIFY(!registry.invoke("digitize.take").has_value());

        MNE_VERIFY(registry.invoke("digitize.connect", JSONObject{{"device", "simulated"}, {"head", utf8_from_path(sample_raw())}, {"seed", 7}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.montage", JSONObject{{"file", utf8_from_path(sample_raw())}}).has_value());
        MNE_COMPARE(history.size(), std::size_t(1));
        MNE_COMPARE(history.back().command, std::string("digitize.montage"));

        const CommandOutcome fiducials = registry.invoke("digitize.take", JSONObject{{"count", 3}});
        MNE_VERIFY(fiducials.has_value());
        const JSONObject rpa = fiducials->to_object()["point"].to_object();
        MNE_COMPARE(rpa["label"].to_std_string(), std::string("RPA"));
        MNE_COMPARE(rpa["frame"].to_std_string(), std::string("head"));
        MNE_VERIFY((vector_of(rpa["position_mm"]) - vector_of(m_oracle["labels"]["RPA"]["position_mm"])).norm() < 1e-3);
        MNE_COMPARE(fiducials->to_object()["next"]["label"].to_std_string(), std::string("HPI 1"));
        // The three points of one command are one change: one undo takes them back
        MNE_COMPARE(history.size(), std::size_t(2));
        MNE_COMPARE(history.back().label, std::string("Take 3 points"));
        MNE_VERIFY(history.back().before.points().empty());
        MNE_COMPARE(history.back().after.points().size(), std::size_t(3));

        // The rest of the head in one command; it ends where the simulated head ends
        const CommandOutcome rest = registry.invoke("digitize.take", JSONObject{{"count", 200}});
        MNE_VERIFY(rest.has_value());
        MNE_COMPARE(rest->to_object()["taken"].to_array().size(), std::size_t(143));
        MNE_VERIFY(rest->to_object()["complete"].to_bool());
        MNE_COMPARE(rest->to_object()["warnings"].to_array().size(), std::size_t(0));
        const JSONObject last = rest->to_object()["point"].to_object();
        MNE_COMPARE(last["label"].to_std_string(), std::string("Extra 78"));
        MNE_VERIFY((vector_of(last["position_mm"]) - vector_of(m_oracle["labels"]["Extra 78"]["position_mm"])).norm() < 1e-3);

        // Every point within 1 um of MNE-Python's
        const CommandOutcome points = registry.invoke("digitize.points");
        MNE_VERIFY(points.has_value());
        const JSONArray listed = points->to_object()["points"].to_array();
        MNE_COMPARE(listed.size(), std::size_t(146));
        for (const char* label : {"LPA", "Nasion", "HPI 1", "HPI 4", "EEG000", "EEG001", "EEG060", "Extra 1"}) {
            const auto found = std::ranges::find_if(listed, [label](const JSONValue& value) { return value.to_object()["label"].to_std_string() == label; });
            MNE_VERIFY2(found != listed.end(), label);
            MNE_VERIFY2((vector_of(found->to_object()["position_mm"]) - vector_of(m_oracle["labels"][label]["position_mm"])).norm() < 1e-3, label);
        }

        // Taking a point again: an unknown label is refused with a hint; the nasion is replaced in place
        const CommandOutcome unknown = registry.invoke("digitize.repeat", JSONObject{{"label", "Nowhere"}});
        MNE_VERIFY(!unknown.has_value());
        MNE_COMPARE(unknown.error().code, std::string("not_found"));
        MNE_VERIFY(unknown.error().hint.find("digitize.points") != std::string::npos);
        MNE_VERIFY(registry.invoke("digitize.repeat", JSONObject{{"label", "Nasion"}}).has_value());
        MNE_COMPARE(digitize_status(session)["next"]["label"].to_std_string(), std::string("Nasion"));
        MNE_VERIFY(digitize_status(session)["next"]["repeat"].to_bool());
        MNE_VERIFY(registry.invoke("digitize.take").has_value());
        MNE_COMPARE(session.digitization().points().size(), std::size_t(146));

        // Undo: the state before a change, assigned back
        const std::size_t changes = history.size();
        MNE_VERIFY(registry.invoke("digitize.remove", JSONObject{{"label", "EEG030"}}).has_value());
        MNE_COMPARE(history.size(), changes + 1);
        MNE_COMPARE(session.digitization().points().size(), std::size_t(145));
        session.set_digitization(history.back().before);
        MNE_COMPARE(session.digitization().points().size(), std::size_t(146));
        session.set_digitization(history.back().after);
        MNE_VERIFY(!session.digitization().find("EEG030").has_value());
        MNE_VERIFY(registry.invoke("digitize.skip", JSONObject{{"label", "EEG030"}}).has_value());
        MNE_VERIFY(session.digitization().complete());
        MNE_VERIFY(!registry.invoke("digitize.skip", JSONObject{{"label", "Nasion"}}).has_value());

        // Nothing changed: no history; the checks follow their thresholds
        const std::size_t before = history.size();
        MNE_VERIFY(registry.invoke("digitize.hpi_coils", JSONObject{{"count", 4}}).has_value());
        MNE_COMPARE(history.size(), before);
        MNE_VERIFY(registry.invoke("digitize.thresholds", JSONObject{{"head_shape_mm", 30.0}}).has_value());
        MNE_COMPARE(session.digitization().thresholds().head_shape_mm, 30.0);
        MNE_COMPARE(history.size(), before + 1);
        MNE_VERIFY(!digitize_status(session)["warnings"].to_array().empty()); // the points on the nose, up to 34.9 mm
        MNE_VERIFY(registry.invoke("digitize.thresholds", JSONObject{{"head_shape_mm", 40.0}}).has_value());
        MNE_VERIFY(digitize_status(session)["warnings"].to_array().empty());

        // Saving
        TemporaryDirectory dir;
        const CommandOutcome saved = registry.invoke("digitize.save", JSONObject{{"file", utf8_from_path(dir.file_path("sample-dig.fif"))}});
        MNE_VERIFY(saved.has_value());
        MNE_COMPARE(saved->to_object()["points"].to_integer(), std::int64_t(145));
        const CommandOutcome bids = registry.invoke("digitize.save_bids", JSONObject{{"root", utf8_from_path(dir.file_path("bids"))}, {"subject", "01"}, {"datatype", "meg"}});
        MNE_VERIFY(bids.has_value());
        MNE_COMPARE(bids->to_object()["files"].to_array().size(), std::size_t(2));
        MNE_COMPARE(session.saved().size(), std::size_t(2));
        const CommandOutcome badBids = registry.invoke("digitize.save_bids", JSONObject{{"root", utf8_from_path(dir.path())}, {"subject", "sub_01"}});
        MNE_VERIFY(!badBids.has_value());
        MNE_COMPARE(badBids.error().code, std::string("invalid_params"));

        // The reference sensor: still where it was after the head moved, then slipped 8 mm
        const CommandOutcome stayed = registry.invoke("digitize.verify", JSONObject{{"label", "Nasion"}});
        MNE_VERIFY(stayed.has_value());
        MNE_VERIFY(!stayed->to_object()["moved"].to_bool(true));
        MNE_VERIFY(stayed->to_object()["distance_mm"].to_double() < 1e-3);
        MNE_VERIFY(registry.invoke("digitize.simulate", JSONObject{{"head_motion_mm", JSONArray{20.0, -10.0, 5.0}}, {"head_rotation_deg", JSONArray{5.0, 0.0, 10.0}}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.verify", JSONObject{{"label", "Nasion"}})->to_object()["distance_mm"].to_double() < 1e-3);
        MNE_VERIFY(registry.invoke("digitize.simulate", JSONObject{{"reference_slip_mm", JSONArray{0.0, 8.0, 0.0}}}).has_value());
        const CommandOutcome moved = registry.invoke("digitize.verify", JSONObject{{"label", "Nasion"}});
        MNE_VERIFY(moved.has_value());
        MNE_VERIFY(moved->to_object()["moved"].to_bool());
        MNE_VERIFY(std::abs(moved->to_object()["distance_mm"].to_double() - 8.0) < 1e-3);
        MNE_COMPARE(digitize_status(session)["warnings"].to_array().at(0)["code"].to_std_string(), std::string("reference_moved"));

        // The live stylus in head coordinates, the view and the head surface
        const CommandOutcome stylus = registry.invoke("digitize.stylus");
        MNE_VERIFY(stylus.has_value());
        MNE_VERIFY(stylus->to_object()["connected"].to_bool());
        MNE_VERIFY(registry.invoke("digitize.view", JSONObject{{"direction", "left"}}).has_value());
        MNE_COMPARE(session.view(), std::string("left"));
        MNE_VERIFY(!registry.invoke("digitize.view", JSONObject{{"direction", "inside"}}).has_value());
        MNE_VERIFY(!registry.invoke("digitize.surface", JSONObject{{"surface", "head.fif"}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.surface").has_value());
        MNE_COMPARE(session.surface()->source, std::string("fsaverage"));

        // The session document, written and read back
        const JSONObject section = session.to_json();
        DigitizeSession restored;
        MNE_VERIFY(restored.from_json(section).has_value());
        MNE_COMPARE(restored.digitization().points().size(), session.digitization().points().size());
        MNE_COMPARE(restored.digitization().skipped(), session.digitization().skipped());
        MNE_COMPARE(restored.montage_source(), session.montage_source());
        MNE_COMPARE(session.montage_source(), utf8_from_path(sample_raw()));
        MNE_VERIFY(restored.digitization().head_position(restored.digitization().points().front())->isApprox(*session.digitization().head_position(session.digitization().points().front())));
        JSONObject broken = section;
        broken.insert("points", JSONArray{JSONObject{{"kind", 1}, {"ident", 1}, {"label", "LPA"}}});
        MNE_VERIFY(!restored.from_json(broken).has_value());

        // Commands of a digitizer without one
        MNE_VERIFY(registry.invoke("digitize.disconnect").has_value());
        const CommandOutcome noDevice = registry.invoke("digitize.simulate", JSONObject{{"reference_slip_mm", JSONArray{1.0, 0.0, 0.0}}});
        MNE_VERIFY(!noDevice.has_value());
        MNE_COMPARE(noDevice.error().code, std::string("not_connected"));
        const CommandOutcome noVerify = registry.invoke("digitize.verify", JSONObject{{"label", "LPA"}});
        MNE_VERIFY(!noVerify.has_value());
        MNE_VERIFY(!noVerify.error().hint.empty());
        MNE_VERIFY(!registry.invoke("digitize.connect", JSONObject{{"device", "usb://fastrak"}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.clear").has_value());
        MNE_VERIFY(session.digitization().points().empty());
    }

    //=========================================================================================================

    void usesTheDigitizationOfAFile()
    {
        if (!std::filesystem::exists(sample_raw())) {
            MNE_SKIP("the MNE sample data is not there");
        }
        // The sample digitized and saved as -dig.fif and as BIDS for EEG and MEG, one electrode skipped
        DigitizeSession session;
        CommandRegistry registry;
        MNE_VERIFY(add_digitize_commands(registry, session).has_value());
        MNE_VERIFY(registry.invoke("digitize.connect", JSONObject{{"device", "simulated"}, {"head", utf8_from_path(sample_raw())}, {"seed", 3}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.montage", JSONObject{{"file", utf8_from_path(sample_raw())}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.take", JSONObject{{"count", 200}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.remove", JSONObject{{"label", "EEG030"}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.skip", JSONObject{{"label", "EEG030"}}).has_value());
        TemporaryDirectory dir;
        const std::filesystem::path fif = dir.file_path("sample-dig.fif");
        MNE_VERIFY(registry.invoke("digitize.save", JSONObject{{"file", utf8_from_path(fif)}}).has_value());
        const CommandOutcome eeg = registry.invoke("digitize.save_bids", JSONObject{{"root", utf8_from_path(dir.file_path("bids"))}, {"subject", "01"}, {"datatype", "eeg"}});
        const CommandOutcome meg = registry.invoke("digitize.save_bids", JSONObject{{"root", utf8_from_path(dir.file_path("bids"))}, {"subject", "01"}, {"datatype", "meg"}});
        MNE_VERIFY(eeg.has_value() && meg.has_value());
        const DigPointSet saved = session.digitization().dig();
        const auto position_of = [](const HeadDigitization& digitization, const std::string& label) {
            const std::optional<std::size_t> index = digitization.find(label);
            return index ? *digitization.head_position(digitization.points()[*index]) : Vector3d::Constant(1.0);
        };

        // The -dig.fif in place of digitizing: the same points in the same order, within 1 um; one undo takes it back
        DigitizeSession loaded;
        std::vector<Recorded> history;
        loaded.set_history([&history](const std::string& command, const std::string& label, const HeadDigitization& before, const HeadDigitization& after) {
            history.push_back(Recorded{command, label, before, after});
        });
        CommandRegistry other;
        MNE_VERIFY(add_digitize_commands(other, loaded).has_value());
        MNE_VERIFY(other.invoke("digitize.load", JSONObject{{"file", utf8_from_path(fif)}}).has_value());
        MNE_COMPARE(history.size(), std::size_t(1));
        MNE_COMPARE(history.back().command, std::string("digitize.load"));
        const DigPointSet again = loaded.digitization().dig();
        MNE_COMPARE(again.size(), saved.size());
        for (std::size_t i = 0; i < saved.size(); ++i) {
            MNE_COMPARE(again[i].kind, saved[i].kind);
            MNE_COMPARE(again[i].ident, saved[i].ident);
            MNE_COMPARE(again[i].coord_frame, FIFFV_COORD_HEAD);
            for (int k = 0; k < 3; ++k) {
                MNE_VERIFY(std::abs(again[i].r[k] - saved[i].r[k]) < 1e-6F);
            }
        }
        MNE_VERIFY(loaded.digitization().complete());
        MNE_VERIFY(loaded.digitization().in_head_coordinates());
        MNE_COMPARE(loaded.digitization().hpi_count(), 4);
        // Head coordinates of a file have no head reference sensor: the stylus cannot add to them until they are cleared
        MNE_VERIFY(loaded.connect_simulated(sample_raw(), 3).has_value());
        MNE_VERIFY(!loaded.take().has_value());
        MNE_VERIFY(!loaded.verify("Nasion").has_value());
        DigitizeSession reread;
        MNE_VERIFY(reread.from_json(loaded.to_json()).has_value());
        MNE_VERIFY(reread.digitization().in_head_coordinates());
        HeadDigitization cleared = loaded.digitization();
        cleared.clear();
        MNE_VERIFY(!cleared.in_head_coordinates());
        loaded.disconnect();
        MNE_COMPARE(loaded.montage_source(), utf8_from_path(fif));
        MNE_VERIFY(digitize_status(loaded)["warnings"].to_array().empty());

        // The recording itself: MNE-Python's points of the sample (the oracle) within 1 um
        MNE_VERIFY(loaded.load(sample_raw()).has_value());
        for (const char* label : {"LPA", "Nasion", "RPA", "HPI 1", "HPI 4", "EEG001", "EEG060", "Extra 1", "Extra 78"}) {
            MNE_VERIFY2((position_of(loaded.digitization(), label) * 1000.0 - vector_of(m_oracle["labels"][label]["position_mm"])).norm() < 1e-3, label);
        }
        MNE_COMPARE(loaded.digitization().points().size(), std::size_t(146));

        // BIDS: the electrodes with the skipped one, and the coils and head shape of MEG
        const std::filesystem::path electrodes = path_from_utf8(eeg->to_object()["files"].to_array().at(0).to_std_string());
        MNE_VERIFY(other.invoke("digitize.load", JSONObject{{"file", utf8_from_path(electrodes)}}).has_value());
        MNE_COMPARE(loaded.digitization().count(FIFFV_POINT_EEG), 60); // EEG000 to EEG060 without EEG030
        MNE_COMPARE(loaded.digitization().skipped(), std::vector<std::string>{"EEG030"});
        MNE_VERIFY(loaded.digitization().complete());
        for (const char* label : {"LPA", "Nasion", "EEG001", "EEG060"}) {
            MNE_VERIFY2((position_of(loaded.digitization(), label) - position_of(session.digitization(), label)).norm() < 1e-6, label);
        }
        const std::filesystem::path system = path_from_utf8(meg->to_object()["files"].to_array().at(1).to_std_string());
        MNE_VERIFY(loaded.load(system).has_value());
        MNE_COMPARE(loaded.digitization().count(FIFFV_POINT_HPI), 4);
        MNE_COMPARE(loaded.digitization().count(FIFFV_POINT_EXTRA), 78);
        for (const char* label : {"RPA", "HPI 2", "Extra 5", "Extra 78"}) {
            MNE_VERIFY2((position_of(loaded.digitization(), label) - position_of(session.digitization(), label)).norm() < 1e-6, label);
        }
        // A session document of a loaded digitization reads back with its montage
        DigitizeSession restored;
        MNE_VERIFY(restored.from_json(loaded.to_json()).has_value());
        MNE_COMPARE(restored.digitization().points().size(), loaded.digitization().points().size());

        // What is no digitization is refused with a hint
        const CommandOutcome wrong = other.invoke("digitize.load", JSONObject{{"file", utf8_from_path(dir.file_path("notes.txt"))}});
        MNE_VERIFY(!wrong.has_value());
        MNE_COMPARE(wrong.error().code, std::string("invalid_params"));
        MNE_VERIFY(!wrong.error().hint.empty());
        MNE_VERIFY(!loaded.load(dir.file_path("missing-dig.fif")).has_value());
        MNE_VERIFY(write_text_file(dir.file_path("bad_coordsystem.json"), "{\"EEGCoordinateSystem\": \"MNI305\"}").has_value());
        MNE_VERIFY(write_text_file(dir.file_path("bad_electrodes.tsv"), "name\tx\ty\tz\nCz\t0\t0\t0.1\n").has_value());
        MNE_VERIFY(!loaded.load(dir.file_path("bad_electrodes.tsv")).has_value());
        MNE_VERIFY(write_text_file(dir.file_path("meg_coordsystem.json"), "{\"MEGCoordinateSystem\": \"CTF\"}").has_value());
        MNE_VERIFY(!loaded.load(dir.file_path("meg_coordsystem.json")).has_value());
        DigPointSet noFiducials;
        DigPoint coil;
        coil.kind = FIFFV_POINT_HPI;
        coil.ident = 1;
        coil.coord_frame = FIFFV_COORD_HEAD;
        coil.r[0] = 0.05F;
        coil.r[1] = 0.0F;
        coil.r[2] = 0.05F;
        noFiducials.push_back(coil);
        MNE_VERIFY(!HeadDigitization::from_dig(noFiducials, "coil only").has_value());
        noFiducials[0].coord_frame = FIFFV_COORD_DEVICE;
        MNE_VERIFY(!HeadDigitization::from_dig(noFiducials, "device frame").has_value());
        // The coordinate system of the electrodes reads them as well; broken sidecars and points are refused
        const std::filesystem::path eegSystem = path_from_utf8(eeg->to_object()["files"].to_array().at(1).to_std_string());
        MNE_VERIFY(loaded.load(eegSystem).has_value());
        MNE_COMPARE(loaded.digitization().count(FIFFV_POINT_EEG), 60);
        const auto refused = [&dir, &loaded](const std::string& name, const std::string& text) {
            return write_text_file(dir.file_path(name), text).has_value() && !loaded.load(dir.file_path(name)).has_value();
        };
        const std::string landmarks = "\"AnatomicalLandmarkCoordinates\": {\"NAS\": [0, 0.1, 0], \"LPA\": [-0.07, 0, 0], \"RPA\": [0.07, 0, 0]}";
        MNE_VERIFY(refused("inch_coordsystem.json", "{\"EEGCoordinateSystem\": \"CapTrak\", \"EEGCoordinateUnits\": \"inch\"}"));
        MNE_VERIFY(refused("nolpa_coordsystem.json", "{\"EEGCoordinateSystem\": \"CapTrak\", \"AnatomicalLandmarkCoordinates\": {\"NAS\": [0, 0.1, 0]}}"));
        MNE_VERIFY(refused("empty_coordsystem.json", "{\"EEGCoordinateSystem\": \"CapTrak\", " + landmarks + "}"));
        MNE_VERIFY(write_text_file(dir.file_path("empty_electrodes.tsv"), "name\tx\ty\tz\n").has_value());
        MNE_VERIFY(!loaded.load(dir.file_path("empty_electrodes.tsv")).has_value());
        MNE_VERIFY(refused("coil_coordsystem.json", "{\"MEGCoordinateSystem\": \"ElektaNeuromag\", " + landmarks + ", \"HeadCoilCoordinates\": {\"coilX\": [0, 0, 0.1]}}"));
        MNE_VERIFY(refused("shape_coordsystem.json", "{\"MEGCoordinateSystem\": \"ElektaNeuromag\", " + landmarks + ", \"DigitizedHeadPoints\": \"none.pos\"}"));
        MNE_VERIFY(write_text_file(dir.file_path("bad.pos"), "1\n1 2 3\n").has_value());
        MNE_VERIFY(refused("pos_coordsystem.json", "{\"MEGCoordinateSystem\": \"ElektaNeuromag\", " + landmarks + ", \"DigitizedHeadPoints\": \"bad.pos\"}"));
        MNE_VERIFY(refused("array_coordsystem.json", "[]"));
        DigPointSet fiducialsOnly = saved;
        DigPoint far = coil;
        far.ident = 40;
        far.coord_frame = FIFFV_COORD_HEAD;
        fiducialsOnly.push_back(far);
        MNE_VERIFY(!HeadDigitization::from_dig(fiducialsOnly, "coil 40").has_value());
        MNE_VERIFY(!HeadDigitization::from_dig(saved, "named", {"Fp1"}).has_value()); // more electrodes than names
    }

    //=========================================================================================================

    void megHelmetWhereMnePythonPutsIt()
    {
        // mne.surface.get_meg_helmet_surf(info) of test_hpiFit_raw.fif with MNE-Python 1.13.2: the 306m helmet moved by
        // the device to head transform of the recording (first, last and mean vertex, m)
        const std::filesystem::path raw = sample_dir().parent_path() / "mne-cpp-test-data" / "MEG" / "sample" / "test_hpiFit_raw.fif";
        if (!std::filesystem::exists(raw)) {
            MNE_SKIP("mne-cpp-test-data is not there");
        }
        const Matrix4d dev_head_t = (Matrix4d() << 0.99705023, -0.05206095, -0.05639238, -0.00087709, 0.05321977, 0.99839717, 0.01924515, -0.0108021, 0.05530008,
                                     -0.02218958, 0.99822301, 0.05346866, 0.0, 0.0, 0.0, 1.0)
                                        .finished();
        const Expected<DigitizeHelmet> helmet = meg_helmet_surface("306m", dev_head_t);
        MNE_VERIFY(helmet.has_value());
        MNE_COMPARE(helmet->vertices.rows(), Eigen::Index(304));
        MNE_COMPARE(helmet->triangles.rows(), Eigen::Index(568));
        MNE_VERIFY((helmet->vertices.row(0).cast<double>().transpose() - Vector3d(-0.027114819, 0.007230478, 0.159628622)).norm() < 1e-6);
        MNE_VERIFY((helmet->vertices.row(303).cast<double>().transpose() - Vector3d(0.056659003, 0.044699105, 0.138999082)).norm() < 1e-6);
        MNE_VERIFY((helmet->vertices.colwise().mean().cast<double>().transpose() - Vector3d(-0.003020159, -0.002992188, 0.080150951)).norm() < 1e-6);
        MNE_VERIFY(!meg_helmet_surface("no_such_system", dev_head_t).has_value());

        // The helmet of a system from its coil types, as mne.channels.channels._get_meg_system
        MNE_COMPARE(meg_helmet_system({3012, 3013, 3024}), std::string("306m"));
        MNE_COMPARE(meg_helmet_system({FIFFV_COIL_NM_122}), std::string("122m"));
        MNE_COMPARE(meg_helmet_system(std::vector<int>(248, FIFFV_COIL_MAGNES_MAG)), std::string("Magnes_3600wh"));
        MNE_COMPARE(meg_helmet_system({FIFFV_COIL_MAGNES_GRAD}), std::string("Magnes_2500wh"));
        MNE_COMPARE(meg_helmet_system({FIFFV_COIL_CTF_GRAD | (3 << 16)}), std::string("CTF_275"));
        MNE_COMPARE(meg_helmet_system({FIFFV_COIL_BABY_GRAD}), std::string("BabySQUID"));
        MNE_VERIFY(meg_helmet_system({FIFFV_COIL_KIT_GRAD}).empty());
        MNE_VERIFY(meg_helmet_system({}).empty());
        MNE_VERIFY(meg_helmet_system({1}).empty());
    }

    //=========================================================================================================

    void mirrorsASessionOfAnotherProcess()
    {
        // The window of MNE Scan shows the service's session: points, digitizer, stylus and view
        DigitizeSession session;
        CommandRegistry registry;
        MNE_VERIFY(add_digitize_commands(registry, session).has_value());
        MNE_VERIFY(registry.invoke("digitize.connect", JSONObject{{"device", "simulated"}, {"seed", 5}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.take", JSONObject{{"count", 10}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.view", JSONObject{{"direction", "left"}}).has_value());
        const CommandOutcome state = registry.invoke("digitize.session");
        MNE_VERIFY(state.has_value());
        MNE_COMPARE(state->to_object()["revision"].to_integer(), static_cast<std::int64_t>(session.revision()));

        DigitizeSession mirror;
        int changes = 0;
        mirror.add_listener([&changes](DigitizeSession::Change) { ++changes; });
        MNE_VERIFY(mirror.mirror(state->to_object()).has_value());
        MNE_COMPARE(mirror.digitization().points().size(), std::size_t(10));
        MNE_COMPARE(mirror.device(), std::string("simulated"));
        MNE_COMPARE(mirror.device_description(), session.device_description());
        MNE_COMPARE(mirror.view(), std::string("left"));
        MNE_COMPARE(mirror.revision(), session.revision());
        MNE_VERIFY(mirror.stylus_head().has_value());
        MNE_VERIFY((*mirror.stylus_head() - *session.stylus_head()).norm() < 1e-9);
        MNE_COMPARE(mirror.digitization().next_target().label, session.digitization().next_target().label);
        MNE_VERIFY(changes > 0);

        // Unchanged since the mirror's revision: no digitization, only the live parts
        const CommandOutcome unchanged = registry.invoke("digitize.session", JSONObject{{"since", static_cast<std::int64_t>(mirror.revision())}});
        MNE_VERIFY(!unchanged->to_object().contains("digitization"));
        MNE_VERIFY(mirror.mirror(unchanged->to_object()).has_value());
        MNE_COMPARE(mirror.digitization().points().size(), std::size_t(10));
        MNE_VERIFY(registry.invoke("digitize.take").has_value());
        MNE_VERIFY(mirror.mirror(registry.invoke("digitize.session", JSONObject{{"since", static_cast<std::int64_t>(mirror.revision())}})->to_object()).has_value());
        MNE_COMPARE(mirror.digitization().points().size(), std::size_t(11));
        // A point to take again and the check of the reference sensor reach the mirror too
        MNE_VERIFY(registry.invoke("digitize.repeat", JSONObject{{"label", "Nasion"}}).has_value());
        MNE_VERIFY(registry.invoke("digitize.verify", JSONObject{{"label", "LPA"}}).has_value());
        MNE_VERIFY(mirror.mirror(session.mirror_json(mirror.revision())).has_value());
        MNE_COMPARE(mirror.digitization().next_target().label, std::string("Nasion"));
        MNE_VERIFY(mirror.digitization().next_target().repeat);
        MNE_VERIFY(mirror.digitization().verification().has_value());
        MNE_VERIFY(std::abs(mirror.digitization().verification()->distance_mm - session.digitization().verification()->distance_mm) < 1e-9);

        // Disconnected: no stylus and no digitizer in the mirror either
        MNE_VERIFY(registry.invoke("digitize.disconnect").has_value());
        MNE_VERIFY(mirror.mirror(session.mirror_json(mirror.revision())).has_value());
        MNE_VERIFY(mirror.device().empty());
        MNE_VERIFY(!mirror.stylus_head().has_value());
        JSONObject broken = session.mirror_json();
        JSONObject digitization = broken["digitization"].to_object();
        digitization.insert("points", JSONArray{JSONObject{{"kind", 1}, {"ident", 1}, {"label", "LPA"}}});
        broken.insert("digitization", digitization);
        MNE_VERIFY(!mirror.mirror(broken).has_value());
    }

private:
    JSONObject m_oracle;
};

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestDigitizeCore, MNE_TEST(standardMontageEqualsMnePython), MNE_TEST(montageOfAFiffDigitization), MNE_TEST(simulatedHeadOfTheMontage), MNE_TEST(mirroredTemplateKeepsFiducialAlignment), MNE_TEST(headSurfaces),
              MNE_TEST(commandsDigitizeTheSample), MNE_TEST(usesTheDigitizationOfAFile), MNE_TEST(megHelmetWhereMnePythonPutsIt),
              MNE_TEST(mirrorsASessionOfAnotherProcess))
