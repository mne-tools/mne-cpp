//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_fiff_head_digitization.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of HeadDigitization and SimulatedDigitizer (T25.1): a simulated stylus digitizes the MNE sample
 *           subject while the head moves, and the digitization gives the sample's points back in head coordinates;
 *           what it saves equals what MNE-Python and MNE-BIDS make of the sample's digitization; every check fires
 *           on a constructed case and stays quiet on the sample.
 *
 *           Reference values are generated with MNE-Python 1.11 and MNE-BIDS 0.17 (mne.channels.read_dig_fif,
 *           mne.channels.make_dig_montage, mne.transforms.get_ras_to_neuromag_trans, mne_bids.write_raw_bids) by
 *           data/make_digitize_oracle.py into data/digitize_oracle.json; check_digitization.py reads the files written
 *           here with MNE-Python.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/acq/fiff/head_digitization.h>
#include <mne/acq/fiff/simulated_digitizer.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/constants.h>
#include <mne/core/dig_point.h>
#include <mne/io/fiff/fiff_dig_io.h>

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
#include <format>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <sstream>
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

const std::filesystem::path kData = DATA_DIR;
const std::filesystem::path kSample = resource_path("data") / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif";

JSONObject read_oracle()
{
    const Expected<std::string> text = read_text_file(kData / "digitize_oracle.json");
    return text ? JSONDocument::from_json(*text).object() : JSONObject();
}

Vector3d vector_of(const JSONArray& values, std::size_t offset = 0)
{
    return {values.at(offset).to_double(), values.at(offset + 1).to_double(), values.at(offset + 2).to_double()};
}

Vector3d position_of(const DigPoint& point)
{
    return {point.r[0], point.r[1], point.r[2]};
}

/** The sample's electrodes as a montage: names "EEG000" ... "EEG060" by ident, as mne.channels.read_dig_fif names them. */
DigitizationMontage sample_montage(const DigPointSet& head, bool positions)
{
    DigitizationMontage montage;
    montage.name = "sample";
    std::array<Vector3d, 3> fiducials;
    for (const DigPoint& point : head) {
        if (point.kind == FIFFV_POINT_EEG) {
            DigitizationElectrode electrode;
            electrode.name = std::format("EEG{:03d}", point.ident);
            electrode.ident = point.ident;
            if (positions) {
                electrode.head_position = position_of(point);
            }
            montage.electrodes.push_back(electrode);
        } else if (point.kind == FIFFV_POINT_CARDINAL) {
            fiducials.at(static_cast<std::size_t>(point.ident - 1)) = position_of(point);
        }
    }
    if (positions) {
        montage.fiducials = fiducials;
    }
    return montage;
}

/** The truth of a target of the simulated head: its position in head coordinates. */
std::optional<Vector3d> truth_of(const DigPointSet& head, int kind, int ident)
{
    for (const DigPoint& point : head) {
        if (point.kind == kind && point.ident == ident) {
            return position_of(point);
        }
    }
    return std::nullopt;
}

/** A head of points on a sphere: fiducials on the axes, coils and electrodes on the upper half, head shape around. */
DigPointSet sphere_head(double radius, int electrodes, int extras)
{
    DigPointSet head;
    const auto add = [&](int kind, int ident, const Vector3d& r) {
        DigPoint point;
        point.kind = kind;
        point.ident = ident;
        point.r[0] = static_cast<float>(r.x());
        point.r[1] = static_cast<float>(r.y());
        point.r[2] = static_cast<float>(r.z());
        point.coord_frame = FIFFV_COORD_HEAD;
        head.push_back(point);
    };
    add(FIFFV_POINT_CARDINAL, 1, {-radius, 0.0, 0.0});
    add(FIFFV_POINT_CARDINAL, 2, {0.0, radius, 0.0});
    add(FIFFV_POINT_CARDINAL, 3, {radius, 0.0, 0.0});
    const auto on_sphere = [radius](double azimuth, double elevation) {
        return Vector3d(radius * std::cos(elevation) * std::cos(azimuth), radius * std::cos(elevation) * std::sin(azimuth), radius * std::sin(elevation));
    };
    for (int coil = 1; coil <= 4; ++coil) {
        add(FIFFV_POINT_HPI, coil, on_sphere(0.4 + 1.4 * coil, 0.5));
    }
    for (int e = 1; e <= electrodes; ++e) {
        add(FIFFV_POINT_EEG, e, on_sphere(0.7 * e, 0.2 + 1.1 * e / electrodes));
    }
    for (int x = 1; x <= extras; ++x) {
        add(FIFFV_POINT_EXTRA, x, on_sphere(0.9 * x + 0.3, 0.1 + 0.05 * x));
    }
    return head;
}

/** Takes every point of the simulated head the digitization asks for, up to @p extras head shape points. */
bool digitize(HeadDigitization& digitization, const SimulatedDigitizer& digitizer, int extras)
{
    while (digitization.next_target().phase != DigitizationPhase::HeadShape || digitization.count(FIFFV_POINT_EXTRA) < extras) {
        const DigitizationTarget target = digitization.next_target();
        const Expected<StylusSample> sample = digitizer.touch(target.kind, target.ident);
        if (!sample || !digitization.take(*sample)) {
            return false;
        }
    }
    return true;
}

std::vector<std::string> codes_of(const std::vector<DigitizationWarning>& warnings)
{
    std::vector<std::string> codes;
    for (const DigitizationWarning& warning : warnings) {
        codes.push_back(warning.code + ":" + warning.label);
    }
    return codes;
}

/** Whether two JSON values are equal, coordinates (arrays of numbers) within 1 um. */
bool same_json(const JSONValue& got, const JSONValue& want)
{
    if (got.is_array() && want.is_array() && got.to_array().size() == want.to_array().size()) {
        for (std::size_t i = 0; i < want.to_array().size(); ++i) {
            const JSONValue& a = got.to_array().at(i);
            const JSONValue& b = want.to_array().at(i);
            if (!(a.is_number() && b.is_number() ? std::abs(a.to_double() - b.to_double()) < 1e-6 : a == b)) {
                return false;
            }
        }
        return true;
    }
    if (got.is_object() && want.is_object()) {
        const JSONObject& a = got.to_object();
        const JSONObject& b = want.to_object();
        return a.size() == b.size() && std::ranges::all_of(b.keys(), [&](const std::string& key) { return a.contains(key) && same_json(a[key], b[key]); });
    }
    return got == want;
}

std::filesystem::path python()
{
    const std::filesystem::path exe = mne::test::find_executable("python3");
    return exe.empty() ? mne::test::find_executable("python") : exe;
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests of HeadDigitization and SimulatedDigitizer.
 */
class TestAcqFiffHeadDigitization
{
public:
    void initTestCase()
    {
        m_oracle = read_oracle();
        MNE_VERIFY2(!m_oracle.empty(), "data/digitize_oracle.json is missing");
    }

    //=========================================================================================================

    void rasToNeuromagEqualsMnePython()
    {
        // mne.transforms.get_ras_to_neuromag_trans on five triplets of fiducials
        const JSONArray cases = m_oracle["ras_to_neuromag"].to_array();
        MNE_COMPARE(cases.size(), std::size_t(5));
        double worst = 0.0;
        for (const JSONValue& item : cases) {
            const JSONObject one = item.to_object();
            const Matrix4d got = ras_to_neuromag_transform(vector_of(one["nasion"].to_array()), vector_of(one["lpa"].to_array()), vector_of(one["rpa"].to_array()));
            const JSONArray rows = one["trans"].to_array();
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    worst = std::max(worst, std::abs(got(r, c) - rows.at(static_cast<std::size_t>(r)).to_array().at(static_cast<std::size_t>(c)).to_double()));
                }
            }
        }
        std::printf("get_ras_to_neuromag_trans: largest difference %.3g\n", worst);
        MNE_VERIFY(worst < 1e-14);
    }

    //=========================================================================================================

    void sampleRecoveredWhileTheHeadMoves()
    {
        if (!std::filesystem::exists(kSample)) {
            MNE_SKIP("the MNE sample data is not there");
        }
        const Expected<DigPointSet> head = read_dig_fif(kSample);
        MNE_VERIFY(head.has_value());
        MNE_COMPARE(head->size(), std::size_t(146));
        SimulatedDigitizer digitizer(*head, 7);
        // The device frame is not the head frame: the head sits away from the transmitter, turned
        MNE_VERIFY(digitizer.head_to_device().translation().norm() > 0.15);
        MNE_VERIFY(std::abs(Quaterniond(digitizer.head_to_device().linear()).w()) < 0.999);

        HeadDigitization digitization;
        digitization.set_montage(sample_montage(*head, true));
        int step = 0;
        while (digitization.next_target().phase != DigitizationPhase::HeadShape || digitization.count(FIFFV_POINT_EXTRA) < 78) {
            const DigitizationTarget target = digitization.next_target();
            const Expected<StylusSample> sample = digitizer.touch(target.kind, target.ident);
            MNE_VERIFY2(sample.has_value(), target.label.c_str());
            MNE_VERIFY(digitization.take(*sample).has_value());
            // Between points the head turns and moves a little; the reference sensor moves with it
            Isometry3d motion = Isometry3d::Identity();
            motion.rotate(AngleAxisd(0.02 * std::sin(0.3 * step), Vector3d(0.3, 0.9, 0.1).normalized()));
            motion.translate(Vector3d(0.002 * std::cos(0.7 * step), -0.001, 0.0015 * std::sin(0.2 * step)));
            digitizer.move_head(motion);
            ++step;
        }
        MNE_VERIFY(digitization.complete());
        MNE_COMPARE(static_cast<int>(digitization.points().size()), 146);

        // Every point back in head coordinates, against what MNE-Python reads of the sample
        std::map<std::pair<int, int>, Vector3d> truth;
        for (const JSONValue& row : m_oracle["sample"].to_object()["points"].to_array()) {
            const JSONArray values = row.to_array();
            truth[{values.at(0).to_int(), values.at(1).to_int()}] = vector_of(values, 2);
        }
        double worst = 0.0;
        for (const DigitizationPoint& point : digitization.points()) {
            const std::optional<Vector3d> position = digitization.head_position(point);
            MNE_VERIFY(position.has_value());
            const auto found = truth.find({point.kind, point.ident});
            MNE_VERIFY2(found != truth.end(), point.label.c_str());
            worst = std::max(worst, (*position - found->second).norm());
        }
        std::printf("146 points of the sample recovered in head coordinates: largest error %.3g m\n", worst);
        MNE_VERIFY(worst < 1e-6);

        // dig() in the order and with the idents of mne.channels.make_dig_montage
        const DigPointSet dig = digitization.dig();
        const JSONArray made = m_oracle["make_dig_montage"].to_object()["points"].to_array();
        MNE_COMPARE(dig.size(), made.size());
        std::size_t i = 0;
        for (const DigPoint& point : dig) {
            const JSONArray want = made.at(i++).to_array();
            MNE_COMPARE(point.kind, want.at(0).to_int());
            MNE_COMPARE(point.ident, want.at(1).to_int());
            MNE_COMPARE(point.coord_frame, FIFFV_COORD_HEAD);
            MNE_VERIFY((position_of(point) - vector_of(want, 2)).norm() < 1e-6);
        }

        // The distances of the list: every electrode on its montage place (the montage is the sample's), every point
        // within the head shape of the others
        const std::vector<DigitizationDistances> distances = digitization.distances();
        MNE_COMPARE(distances.size(), digitization.points().size());
        double shape = 0.0;
        for (std::size_t p = 0; p < distances.size(); ++p) {
            MNE_VERIFY(distances[p].head_shape_mm.has_value());
            shape = std::max(shape, *distances[p].head_shape_mm);
            MNE_COMPARE(distances[p].montage_mm.has_value(), digitization.points()[p].kind == FIFFV_POINT_EEG);
            MNE_VERIFY(distances[p].montage_mm.value_or(0.0) < 1e-3);
        }
        std::printf("largest distance from the head shape of the other points: %.1f mm\n", shape);
        MNE_VERIFY(shape > 20.0 && shape < 40.0);

        // No check finds anything on a real head
        const std::vector<DigitizationWarning> warnings = digitization.warnings();
        for (const DigitizationWarning& warning : warnings) {
            std::printf("unexpected warning %s: %s\n", warning.code.c_str(), warning.message.c_str());
        }
        MNE_VERIFY(warnings.empty());
    }

    //=========================================================================================================

    void savedAsMnePythonAndMneBidsWriteIt()
    {
        if (!std::filesystem::exists(kSample)) {
            MNE_SKIP("the MNE sample data is not there");
        }
        const Expected<DigPointSet> head = read_dig_fif(kSample);
        MNE_VERIFY(head.has_value());
        const SimulatedDigitizer digitizer(*head, 11);
        HeadDigitization digitization;
        digitization.set_montage(sample_montage(*head, false));
        MNE_VERIFY(digitize(digitization, digitizer, 78));

        TemporaryDirectory dir;
        MNE_VERIFY(dir.is_valid());
        const std::filesystem::path fif = dir.file_path("sample-dig.fif");
        MNE_VERIFY(digitization.save_fif(fif).has_value());
        const Expected<DigPointSet> read = read_dig_fif(fif);
        MNE_VERIFY(read.has_value());
        const JSONArray want = m_oracle["sample"].to_object()["points"].to_array();
        MNE_COMPARE(read->size(), want.size());
        std::size_t i = 0;
        for (const DigPoint& point : *read) {
            const JSONArray row = want.at(i++).to_array();
            MNE_COMPARE(point.kind, row.at(0).to_int());
            MNE_COMPARE(point.ident, row.at(1).to_int());
            MNE_COMPARE(point.coord_frame, FIFFV_COORD_HEAD);
            MNE_VERIFY((position_of(point) - vector_of(row, 2)).norm() < 1e-6);
        }

        // BIDS: the electrodes and coordinate systems of MNE-BIDS
        const Expected<std::vector<std::filesystem::path>> eeg = digitization.save_bids(dir.file_path("bids"), "01", "01", "eeg");
        MNE_VERIFY(eeg.has_value());
        MNE_COMPARE(eeg->size(), std::size_t(2));
        const JSONObject bidsEeg = m_oracle["bids_eeg"].to_object();
        const std::filesystem::path eegFolder = dir.file_path("bids") / "sub-01" / "ses-01" / "eeg";
        MNE_VERIFY(std::filesystem::exists(eegFolder / std::string(bidsEeg["electrodes_file"].to_string())));
        MNE_VERIFY(std::filesystem::exists(eegFolder / std::string(bidsEeg["coordsystem_file"].to_string())));
        const Expected<std::string> tsv = read_text_file(eegFolder / std::string(bidsEeg["electrodes_file"].to_string()));
        MNE_VERIFY(tsv.has_value());
        std::map<std::string, std::string> rows;
        std::istringstream lines(*tsv);
        for (std::string line; std::getline(lines, line);) {
            rows[line.substr(0, line.find('\t'))] = line;
        }
        // Every row MNE-BIDS writes, within float32 rounding (EEG000, the reference, is no channel of MNE-BIDS' recording)
        const auto values_of = [](const std::string& line) {
            const StringList fields = split(line, '\t');
            return fields.size() == 4 ? std::optional<Vector3d>(Vector3d(to_double(fields[1]).value_or(1e9), to_double(fields[2]).value_or(1e9), to_double(fields[3]).value_or(1e9)))
                                      : std::nullopt;
        };
        int matched = 0;
        double worst = 0.0;
        for (const JSONValue& line : bidsEeg["electrodes_tsv"].to_array()) {
            const std::string text(line.to_string());
            const std::string name = text.substr(0, text.find('\t'));
            if (name.starts_with("EEG")) {
                const std::optional<Vector3d> got = values_of(rows[name]);
                const std::optional<Vector3d> wanted = values_of(text);
                MNE_VERIFY2(got && wanted, name.c_str());
                worst = std::max(worst, (*got - *wanted).norm());
                ++matched;
            }
        }
        std::printf("electrodes.tsv: largest difference from MNE-BIDS %.3g m\n", worst);
        MNE_VERIFY(worst < 1e-6);
        MNE_COMPARE(matched, 60);
        MNE_VERIFY(rows.contains("EEG000"));
        const Expected<std::string> system = read_text_file(eegFolder / std::string(bidsEeg["coordsystem_file"].to_string()));
        MNE_VERIFY(system.has_value());
        const JSONObject gotSystem = JSONDocument::from_json(*system).object();
        const JSONObject wantSystem = bidsEeg["coordsystem"].to_object();
        for (const std::string& key : wantSystem.keys()) {
            MNE_VERIFY2(same_json(gotSystem[key], wantSystem[key]), key.c_str());
        }
        MNE_COMPARE(gotSystem.size(), wantSystem.size());

        const Expected<std::vector<std::filesystem::path>> meg = digitization.save_bids(dir.file_path("bids"), "01", "01", "meg");
        MNE_VERIFY(meg.has_value());
        MNE_COMPARE(meg->size(), std::size_t(2));
        const JSONObject bidsMeg = m_oracle["bids_meg"].to_object();
        const std::filesystem::path megFolder = dir.file_path("bids") / "sub-01" / "ses-01" / "meg";
        const Expected<std::string> megText = read_text_file(megFolder / std::string(bidsMeg["coordsystem_file"].to_string()));
        MNE_VERIFY(megText.has_value());
        const JSONObject gotMeg = JSONDocument::from_json(*megText).object();
        const JSONObject wantMeg = bidsMeg["coordsystem"].to_object();
        for (const std::string& key : wantMeg.keys()) {
            if (key == "HeadCoilCoordinates" || key == "AnatomicalLandmarkCoordinates") {
                // MNE-BIDS lists the fiducials among the coils and the coils among the landmarks; each value is equal
                const JSONObject got = gotMeg[key].to_object();
                const JSONObject wanted = wantMeg[key].to_object();
                for (const std::string& name : got.keys()) {
                    MNE_VERIFY2(same_json(got[name], wanted[name]), name.c_str());
                }
                MNE_COMPARE(got.size(), key == "HeadCoilCoordinates" ? std::size_t(4) : std::size_t(3));
            } else {
                MNE_VERIFY2(same_json(gotMeg[key], wantMeg[key]), key.c_str());
            }
        }
        MNE_COMPARE(gotMeg["DigitizedHeadPoints"].to_std_string(), std::string("sub-01_ses-01_headshape.pos"));

        // MNE-Python reads every file as the oracle says
        const std::filesystem::path exe = python();
        if (exe.empty()) {
            std::printf("SKIP the reading with MNE-Python: no python\n");
            return;
        }
        const JSONObject spec{{"oracle", utf8_from_path(kData / "digitize_oracle.json")},
                              {"fif", utf8_from_path(fif)},
                              {"eeg", utf8_from_path(eegFolder)},
                              {"meg", utf8_from_path(megFolder)}};
        const std::filesystem::path specPath = dir.file_path("spec.json");
        MNE_VERIFY(write_text_file(specPath, JSONDocument(spec).to_json()).has_value());
        ProcessOptions options;
        options.timeout = std::chrono::milliseconds(300000);
        const ProcessResult process = run_process(exe, std::vector<std::string>{CHECK_SCRIPT, utf8_from_path(specPath)}, options);
        MNE_VERIFY(process.started && !process.timed_out);
        const std::string output(trimmed(process.std_out));
        if (process.exit_code == 2) {
            std::printf("SKIP the reading with MNE-Python: %s\n", output.c_str());
            return;
        }
        MNE_VERIFY2(process.exit_code == 0 && output.ends_with("OK"), (output + "\n" + process.std_err).c_str());
    }

    //=========================================================================================================

    void fiducialAsymmetryFires()
    {
        // A head whose LPA lies 60 mm and RPA 90 mm from the origin: 30 mm apart
        DigPointSet head = sphere_head(0.09, 0, 0);
        for (DigPoint& point : head) {
            if (point.kind == FIFFV_POINT_CARDINAL && point.ident == 1) {
                point.r[0] = -0.06F;
            }
        }
        const SimulatedDigitizer digitizer(head, 3);
        HeadDigitization digitization;
        MNE_VERIFY(digitization.set_hpi_count(0).has_value());
        MNE_VERIFY(digitize(digitization, digitizer, 0));
        const std::vector<DigitizationWarning> warnings = digitization.warnings();
        MNE_COMPARE(codes_of(warnings), std::vector<std::string>{"fiducial_asymmetry:LPA/RPA"});
        MNE_VERIFY(std::abs(warnings.front().distance_mm - 30.0) < 1e-3);
        MNE_COMPARE(warnings.front().threshold_mm, 20.0);
        MNE_VERIFY(!warnings.front().hint.empty());

        // Symmetric: nothing
        const SimulatedDigitizer symmetric(sphere_head(0.09, 0, 0), 3);
        HeadDigitization quiet;
        MNE_VERIFY(quiet.set_hpi_count(0).has_value());
        MNE_VERIFY(digitize(quiet, symmetric, 0));
        MNE_VERIFY(quiet.warnings().empty());
    }

    //=========================================================================================================

    void farFromHeadShapeFires()
    {
        // 16 head shape points on a sphere of 90 mm, the 17th 60 mm outside
        DigPointSet head = sphere_head(0.09, 0, 17);
        for (DigPoint& point : head) {
            if (point.kind == FIFFV_POINT_EXTRA && point.ident == 17) {
                const Vector3d r = position_of(point) * (0.15 / 0.09);
                point.r[0] = static_cast<float>(r.x());
                point.r[1] = static_cast<float>(r.y());
                point.r[2] = static_cast<float>(r.z());
            }
        }
        const SimulatedDigitizer digitizer(head, 5);
        HeadDigitization digitization;
        MNE_VERIFY(digitize(digitization, digitizer, 16));
        MNE_VERIFY(digitization.warnings().empty());
        MNE_VERIFY(digitize(digitization, digitizer, 17));
        const std::vector<DigitizationWarning> warnings = digitization.warnings();
        MNE_COMPARE(codes_of(warnings), std::vector<std::string>{"far_from_head_shape:Extra 17"});
        MNE_VERIFY(std::abs(warnings.front().distance_mm - 60.0) < 0.1);

        // Too few points: no sphere, no check
        HeadDigitization few;
        MNE_VERIFY(few.set_hpi_count(0).has_value());
        DigPointSet small = sphere_head(0.09, 0, 2);
        for (DigPoint& point : small) {
            if (point.kind == FIFFV_POINT_EXTRA && point.ident == 2) {
                point.r[2] = 0.3F;
            }
        }
        MNE_VERIFY(digitize(few, SimulatedDigitizer(small, 5), 2));
        MNE_VERIFY(few.warnings().empty());
    }

    //=========================================================================================================

    void farFromMontageFires()
    {
        // The montage is the head itself, scaled by 1; electrode 5 is taken 50 mm from its place
        const DigPointSet head = sphere_head(0.09, 12, 0);
        DigitizationMontage montage;
        montage.name = "sphere";
        for (const DigPoint& point : head) {
            if (point.kind == FIFFV_POINT_EEG) {
                montage.electrodes.push_back(DigitizationElectrode{std::format("E{}", point.ident), point.ident, position_of(point)});
            }
        }
        montage.fiducials = std::array<Vector3d, 3>{Vector3d(-0.09, 0.0, 0.0), Vector3d(0.0, 0.09, 0.0), Vector3d(0.09, 0.0, 0.0)};
        const SimulatedDigitizer digitizer(head, 9);
        HeadDigitization digitization;
        digitization.set_montage(montage);
        while (digitization.next_target().phase != DigitizationPhase::HeadShape) {
            const DigitizationTarget target = digitization.next_target();
            const std::optional<Vector3d> truth = truth_of(head, target.kind, target.ident);
            MNE_VERIFY(truth.has_value());
            const Vector3d position = target.label == "E5" ? Vector3d(*truth + Vector3d(0.0, 0.05, 0.0)) : *truth;
            MNE_VERIFY(digitization.take(digitizer.at(position)).has_value());
        }
        std::vector<std::string> codes = codes_of(digitization.warnings());
        MNE_VERIFY(std::ranges::find(codes, "far_from_montage:E5") != codes.end());
        MNE_COMPARE(static_cast<int>(std::ranges::count_if(codes, [](const std::string& code) { return code.starts_with("far_from_montage"); })), 1);
        const std::optional<Vector3d> expected = digitization.montage_position(digitization.montage().electrodes.at(4));
        MNE_VERIFY(expected.has_value());
        MNE_VERIFY((*expected - *truth_of(head, FIFFV_POINT_EEG, 5)).norm() < 1e-6);

        // Taken again where it belongs: quiet
        MNE_VERIFY(digitization.repeat("E5").has_value());
        MNE_VERIFY(digitization.next_target().repeat);
        MNE_VERIFY(digitization.take(*digitizer.touch(FIFFV_POINT_EEG, 5)).has_value());
        MNE_VERIFY(digitization.warnings().empty());

        // A head twice as wide and deep as the template: the montage is scaled to it
        DigPointSet wide = sphere_head(0.09, 12, 0);
        for (DigPoint& point : wide) {
            point.r[0] *= 1.2F;
            point.r[1] *= 1.1F;
            point.r[2] *= 1.15F;
        }
        HeadDigitization scaled;
        scaled.set_montage(montage);
        MNE_VERIFY(digitize(scaled, SimulatedDigitizer(wide, 9), 0));
        MNE_VERIFY(scaled.warnings().empty());
        const std::optional<Vector3d> wideExpected = scaled.montage_position(scaled.montage().electrodes.at(4));
        MNE_VERIFY((*wideExpected - *truth_of(wide, FIFFV_POINT_EEG, 5)).norm() < 1e-6);
    }

    //=========================================================================================================

    void movedReferenceFires()
    {
        const DigPointSet head = sphere_head(0.09, 4, 3);
        SimulatedDigitizer digitizer(head, 13);
        HeadDigitization digitization;
        MNE_VERIFY(digitize(digitization, digitizer, 3));

        // The sensor stays: the nasion taken again lands where it was
        const Expected<DigitizationVerification> stayed = digitization.verify("Nasion", *digitizer.touch(FIFFV_POINT_CARDINAL, 2));
        MNE_VERIFY(stayed.has_value());
        MNE_VERIFY(stayed->distance_mm < 1e-6);
        MNE_VERIFY(digitization.warnings().empty());

        // Head motion alone does not move it
        digitizer.move_head(Isometry3d(Translation3d(0.05, -0.02, 0.01) * AngleAxisd(0.4, Vector3d::UnitZ())));
        MNE_VERIFY(digitization.verify("Nasion", *digitizer.touch(FIFFV_POINT_CARDINAL, 2))->distance_mm < 1e-6);

        // The sensor slips 8 mm on the head
        digitizer.slip_reference(Vector3d(0.0, 0.008, 0.0));
        const Expected<DigitizationVerification> moved = digitization.verify("Nasion", *digitizer.touch(FIFFV_POINT_CARDINAL, 2));
        MNE_VERIFY(moved.has_value());
        MNE_VERIFY(std::abs(moved->distance_mm - 8.0) < 1e-3);
        const std::vector<DigitizationWarning> warnings = digitization.warnings();
        MNE_COMPARE(codes_of(warnings), std::vector<std::string>{"reference_moved:Nasion"});
        MNE_COMPARE(warnings.front().threshold_mm, 5.0);

        // Taking the nasion again ends the verification
        MNE_VERIFY(digitization.repeat("Nasion").has_value());
        MNE_VERIFY(digitization.take(*digitizer.touch(FIFFV_POINT_CARDINAL, 2)).has_value());
        MNE_VERIFY(!digitization.verification().has_value());

        // Only a fiducial taken can be verified
        MNE_VERIFY(!digitization.verify("HPI 1", *digitizer.touch(FIFFV_POINT_HPI, 1)).has_value());
        MNE_VERIFY(!HeadDigitization().verify("LPA", *digitizer.touch(FIFFV_POINT_CARDINAL, 1)).has_value());
    }

    //=========================================================================================================

    void orderRepeatRemoveSkip()
    {
        const DigPointSet head = sphere_head(0.09, 3, 4);
        const SimulatedDigitizer digitizer(head, 17);
        HeadDigitization digitization;
        DigitizationMontage montage;
        montage.name = "three";
        for (int e = 1; e <= 3; ++e) {
            montage.electrodes.push_back(DigitizationElectrode{std::format("E{}", e), e, std::nullopt});
        }
        digitization.set_montage(montage);
        MNE_VERIFY(digitization.set_hpi_count(2).has_value());
        MNE_VERIFY(!digitization.set_hpi_count(-1).has_value());
        MNE_VERIFY(!digitization.set_hpi_count(33).has_value());

        // The order: LPA, nasion, RPA, the coils, the electrodes, then head shape points
        std::vector<std::string> order;
        for (int i = 0; i < 10; ++i) {
            const DigitizationTarget target = digitization.next_target();
            order.push_back(target.label);
            MNE_VERIFY(digitization.take(*digitizer.touch(target.kind, target.ident)).has_value());
        }
        MNE_COMPARE(order, (std::vector<std::string>{"LPA", "Nasion", "RPA", "HPI 1", "HPI 2", "E1", "E2", "E3", "Extra 1", "Extra 2"}));
        MNE_COMPARE(to_string(digitization.next_target().phase), std::string_view("head_shape"));
        MNE_VERIFY(digitization.complete());

        // Removing an electrode makes it the next point; removing a head shape point renumbers the later ones
        MNE_VERIFY(digitization.remove("E2").has_value());
        MNE_COMPARE(digitization.next_target().label, std::string("E2"));
        MNE_VERIFY(!digitization.complete());
        MNE_VERIFY(digitization.take(*digitizer.touch(FIFFV_POINT_EEG, 2)).has_value());
        MNE_VERIFY(digitization.remove("Extra 1").has_value());
        MNE_COMPARE(digitization.count(FIFFV_POINT_EXTRA), 1);
        MNE_VERIFY(digitization.find("Extra 1").has_value());
        MNE_VERIFY(!digitization.find("Extra 2").has_value());
        MNE_VERIFY(!digitization.remove("Extra 9").has_value());

        // Skipping an electrode: written as missing, the next point moves on; taking it again undoes the skip
        MNE_VERIFY(digitization.skip("E3").has_value());
        MNE_VERIFY(!digitization.find("E3").has_value());
        MNE_VERIFY(digitization.complete());
        MNE_COMPARE(digitization.skipped(), std::vector<std::string>{"E3"});
        MNE_VERIFY(!digitization.skip("Fz").has_value());
        MNE_VERIFY(digitization.repeat("E3").has_value());
        MNE_VERIFY(!digitization.next_target().repeat);
        MNE_VERIFY(digitization.take(*digitizer.touch(FIFFV_POINT_EEG, 3)).has_value());
        MNE_VERIFY(digitization.skipped().empty());

        // Repeating the RPA replaces it, in place
        const std::size_t before = digitization.points().size();
        MNE_VERIFY(digitization.repeat("RPA").has_value());
        MNE_VERIFY(digitization.next_target().repeat);
        MNE_COMPARE(digitization.take(*digitizer.touch(FIFFV_POINT_CARDINAL, 3)).value(), std::size_t(2));
        MNE_COMPARE(digitization.points().size(), before);
        MNE_VERIFY(!digitization.repeat("Nowhere").has_value());
        MNE_VERIFY(digitization.repeat("HPI 2").has_value());
        digitization.cancel_repeat();
        MNE_COMPARE(digitization.next_target().phase, DigitizationPhase::HeadShape);

        // Fewer coils drop the others; a new montage keeps the electrodes it names
        MNE_VERIFY(digitization.set_hpi_count(1).has_value());
        MNE_COMPARE(digitization.count(FIFFV_POINT_HPI), 1);
        montage.electrodes.erase(montage.electrodes.begin());
        digitization.set_montage(montage);
        MNE_COMPARE(digitization.count(FIFFV_POINT_EEG), 2);

        // A copy is a state: undo is assigning it back
        const HeadDigitization saved = digitization;
        digitization.clear();
        MNE_VERIFY(digitization.points().empty());
        MNE_VERIFY(!digitization.reference_to_head().has_value());
        MNE_VERIFY(digitization.dig().empty());
        digitization = saved;
        MNE_COMPARE(digitization.points().size(), saved.points().size());
        MNE_VERIFY(digitization.reference_to_head().has_value());

        // Points restored from a session: as they were; a label twice, a kind of no digitization or fiducials without
        // a head frame are refused and change nothing
        HeadDigitization restored;
        MNE_VERIFY(restored.restore(saved.points(), saved.skipped()).has_value());
        MNE_VERIFY(restored.head_position(restored.points().back())->isApprox(*saved.head_position(saved.points().back())));
        std::vector<DigitizationPoint> twice = saved.points();
        twice.push_back(twice.front());
        MNE_VERIFY(!restored.restore(twice, {}).has_value());
        std::vector<DigitizationPoint> foreign = saved.points();
        foreign.back().kind = 99;
        MNE_VERIFY(!restored.restore(foreign, {}).has_value());
        std::vector<DigitizationPoint> flat = saved.points();
        flat[2].reference = flat[0].reference;
        MNE_VERIFY(!restored.restore(flat, {}).has_value());
        MNE_COMPARE(restored.points().size(), saved.points().size());
    }

    //=========================================================================================================

    void refusedInput()
    {
        const SimulatedDigitizer digitizer(sphere_head(0.09, 0, 0), 19);
        HeadDigitization digitization;
        // No reference sensor: not finite
        StylusSample lost = *digitizer.touch(FIFFV_POINT_CARDINAL, 1);
        lost.reference = Vector3d::Constant(std::numeric_limits<double>::quiet_NaN());
        const Expected<std::size_t> refused = digitization.take(lost);
        MNE_VERIFY(!refused.has_value());
        MNE_COMPARE(refused.error().code, ErrorCode::InvalidArgument);
        MNE_VERIFY(digitization.points().empty());

        // RPA on the LPA: no head frame, so it is not taken
        MNE_VERIFY(digitization.take(*digitizer.touch(FIFFV_POINT_CARDINAL, 1)).has_value());
        MNE_VERIFY(digitization.take(*digitizer.touch(FIFFV_POINT_CARDINAL, 2)).has_value());
        const Expected<std::size_t> collinear = digitization.take(*digitizer.touch(FIFFV_POINT_CARDINAL, 1));
        MNE_VERIFY(!collinear.has_value());
        MNE_VERIFY(std::string(collinear.error().what()).find("head frame") != std::string::npos);
        MNE_COMPARE(digitization.next_target().label, std::string("RPA"));

        // Nothing to save without the head frame
        TemporaryDirectory dir;
        MNE_VERIFY(!digitization.save_fif(dir.file_path("none-dig.fif")).has_value());
        MNE_VERIFY(!digitization.save_bids(dir.path(), "01", "", "eeg").has_value());
        MNE_VERIFY(digitization.take(*digitizer.touch(FIFFV_POINT_CARDINAL, 3)).has_value());
        MNE_VERIFY(!digitization.save_bids(dir.path(), "01", "", "anat").has_value());
        MNE_VERIFY(!digitization.save_bids(dir.path(), "sub_01", "", "eeg").has_value());
        MNE_VERIFY(!digitization.save_bids(dir.path(), "", "", "eeg").has_value());
        MNE_VERIFY(digitization.save_bids(dir.path(), "01", "", "eeg").has_value());
        MNE_VERIFY(std::filesystem::exists(dir.path() / "sub-01" / "eeg" / "sub-01_space-CapTrak_coordsystem.json"));
        // Without head shape points the MEG digitization has no .pos
        const Expected<std::vector<std::filesystem::path>> meg = digitization.save_bids(dir.path(), "01", "", "meg");
        MNE_VERIFY(meg.has_value());
        MNE_COMPARE(meg->size(), std::size_t(1));

        // A simulated point that is not on the head
        MNE_VERIFY(!digitizer.touch(FIFFV_POINT_EEG, 99).has_value());
        MNE_VERIFY(!digitizer.hover(FIFFV_POINT_EEG, 99, 0.01).has_value());
        const Expected<StylusSample> hovering = digitizer.hover(FIFFV_POINT_CARDINAL, 2, 0.02);
        MNE_VERIFY(hovering.has_value());
        const std::optional<Vector3d> above = digitization.head_position(DigitizationPoint{0, 0, "", hovering->stylus_in_reference()});
        MNE_VERIFY(above.has_value());
        MNE_VERIFY(std::abs((*above - Vector3d(0.0, 0.09, 0.0)).norm() - 0.02) < 1e-6);
    }

private:
    JSONObject m_oracle;
};

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestAcqFiffHeadDigitization, MNE_TEST(rasToNeuromagEqualsMnePython), MNE_TEST(sampleRecoveredWhileTheHeadMoves), MNE_TEST(savedAsMnePythonAndMneBidsWriteIt),
              MNE_TEST(fiducialAsymmetryFires), MNE_TEST(farFromHeadShapeFires), MNE_TEST(farFromMontageFires), MNE_TEST(movedReferenceFires),
              MNE_TEST(orderRepeatRemoveSkip), MNE_TEST(refusedInput))
