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
 *           Reference values are generated with MNE-Python 1.11 (mne.channels.make_standard_montage with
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
        const Expected<DigitizationMontage> montage = standard_digitization_montage("standard_1020");
        MNE_VERIFY(montage.has_value());
        const JSONObject want = m_oracle["standard_1020"].to_object();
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
        std::printf("standard_1020 in its head frame: largest difference from MNE-Python %.3g m\n", worst);
        MNE_VERIFY(worst < 1e-6);
        MNE_VERIFY(!standard_digitization_montage("standard_9999").has_value());
        MNE_VERIFY(standard_digitization_montage("standard_1005")->electrodes.size() > 300);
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
        MNE_COMPARE(session.montage_source(), std::string("standard_1020"));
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
        MNE_VERIFY(!session.set_montage("standard_9999").has_value());
        session.disconnect();
        MNE_VERIFY(session.device().empty());
        MNE_VERIFY(!session.take().has_value());
    }

    //=========================================================================================================

    void headSurfaces()
    {
        const Expected<DigitizeHeadSurface> fsaverage = fsaverage_head_surface();
        MNE_VERIFY(fsaverage.has_value());
        MNE_VERIFY(fsaverage->is_template);
        MNE_VERIFY(fsaverage->vertices.rows() > 1000);
        // The fiducials of fsaverage in their own head frame lie on the axes, as get_ras_to_neuromag_trans puts them,
        // and are those of the montage standard_1020: the two share the frame
        MNE_VERIFY(std::abs(fsaverage->fiducials[0].y()) < 1e-9 && std::abs(fsaverage->fiducials[1].x()) < 1e-9);
        const Expected<DigitizationMontage> montage = standard_digitization_montage("standard_1020");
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
        MNE_COMPARE(registry.list("digitize.").size(), std::size_t(19));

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

private:
    JSONObject m_oracle;
};

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestDigitizeCore, MNE_TEST(standardMontageEqualsMnePython), MNE_TEST(montageOfAFiffDigitization), MNE_TEST(simulatedHeadOfTheMontage), MNE_TEST(headSurfaces),
              MNE_TEST(commandsDigitizeTheSample))
