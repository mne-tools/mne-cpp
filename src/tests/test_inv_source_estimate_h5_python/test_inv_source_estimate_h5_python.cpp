//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_source_estimate_h5_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_source_estimate_h5, write_source_estimate_h5 and MixedSourceEstimate against MNE-Python 1.13.2.
 *
 * The expected values were generated with MNE-Python 1.13.2 (data/make_stc_oracle.py, stc_oracle.json): source
 * estimates of every kind saved by MNE-Python (surface and vector dSPM of the sample data's auditory response,
 * volume dSPM, a mixed estimate), what mne.read_source_estimate reads from them (bit for bit, by SHA-256) and
 * where the auditory peak lands (vertex 70819 of the left superior temporal gyrus, at 99.9 ms). The files MNE-CPP
 * writes were read back by MNE-Python (make_stc_oracle.py --verify, mnecpp_written_oracle.json).
 *
 * MNE-Python bug documented here (not implemented): mne.read_source_estimate sorts the vertices of only the first
 * two source spaces, so a mixed estimate with unsorted vertices fails to load (mixed_unsorted-stc.h5); MNE-CPP
 * sorts every space with its rows.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/h5io_variants.h"
#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/inv/mixed_source_estimate.h>
#include <mne/inv/source_estimate.h>
#include <mne/inv/source_estimate_h5.h>
#include <mne/inv/vol_source_estimate.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <functional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

const std::filesystem::path kData = STC_TEST_DATA_DIR;

JSONDocument load(const char* name)
{
    return JSONDocument::from_json(read_text_file(kData / name).value_or(std::string()));
}

std::string hex_of(const SHA256::Digest& digest)
{
    std::string out;
    for (const std::byte b : digest) {
        out += std::format("{:02x}", static_cast<unsigned>(b));
    }
    return out;
}

/** The SHA-256 of the data as numpy's C-order little-endian float64 (rows of a vector estimate are x, y, z). */
std::string data_sha256(const Eigen::MatrixXd& data)
{
    SHA256 sha;
    for (Eigen::Index r = 0; r < data.rows(); ++r) {
        for (Eigen::Index c = 0; c < data.cols(); ++c) {
            const auto bits = std::bit_cast<std::uint64_t>(data(r, c));
            std::array<std::byte, 8> bytes{};
            for (std::size_t i = 0; i < 8; ++i) {
                bytes[i] = static_cast<std::byte>((bits >> (8 * i)) & 0xFF);
            }
            sha.update(bytes);
        }
    }
    return hex_of(sha.digest());
}

std::string vertices_sha256(const std::vector<VertexIndex>& vertices)
{
    SHA256 sha;
    for (const VertexIndex v : vertices) {
        const auto bits = static_cast<std::uint64_t>(static_cast<std::int64_t>(v.value()));
        std::array<std::byte, 8> bytes{};
        for (std::size_t i = 0; i < 8; ++i) {
            bytes[i] = static_cast<std::byte>((bits >> (8 * i)) & 0xFF);
        }
        sha.update(bytes);
    }
    return hex_of(sha.digest());
}

const char* class_of(const SourceEstimate& stc)
{
    const bool vector = !stc.vertices.empty() && stc.data.rows() == 3 * std::ssize(stc.vertices);
    switch (stc.sourceSpaceType) {
        case SourceSpaceType::Volume:
        case SourceSpaceType::Discrete:
            return vector ? "VolVectorSourceEstimate" : "VolSourceEstimate";
        case SourceSpaceType::Mixed:
            return vector ? "MixedVectorSourceEstimate" : "MixedSourceEstimate";
        default:
            return vector ? "VectorSourceEstimate" : "SourceEstimate";
    }
}

const char* src_type_of(const SourceEstimate& stc)
{
    switch (stc.sourceSpaceType) {
        case SourceSpaceType::Volume:
            return "volume";
        case SourceSpaceType::Mixed:
            return "mixed";
        case SourceSpaceType::Discrete:
            return "discrete";
        default:
            return "surface";
    }
}

/** What MNE-Python read (an oracle entry) against an estimate MNE-CPP holds; empty if they agree. */
std::string check(const SourceEstimate& stc, const JSONObject& o)
{
    if (o["class"].to_string() != class_of(stc) || o["src_type"].to_string() != src_type_of(stc)) {
        return std::format("{} {} instead of {} {}", class_of(stc), src_type_of(stc), o["class"].to_string(), o["src_type"].to_string());
    }
    if (o["subject"].to_string() != stc.subject) {
        return "the subject differs";
    }
    // MNE-CPP holds tmin and tstep in single precision
    if (static_cast<float>(o["tmin"].to_double()) != stc.tmin || static_cast<float>(o["tstep"].to_double()) != stc.tstep) {
        return std::format("tmin {} tstep {} instead of {} {}", stc.tmin, stc.tstep, o["tmin"].to_double(), o["tstep"].to_double());
    }
    std::vector<int> sizes;
    for (const JSONValue& v : o["space_sizes"].to_array()) {
        sizes.push_back(static_cast<int>(v.to_integer()));
    }
    if (sizes != stc.spaceSizes) {
        return "the source spaces differ";
    }
    if (o["vertices_sha256"].to_string() != vertices_sha256(stc.vertices)) {
        return "the vertices differ";
    }
    if (o["data_sha256"].to_string() != data_sha256(stc.data)) {
        return "the data differ";
    }
    return {};
}

/** The aparc label of a vertex of the left hemisphere, as MNE-Python names it ("superiortemporal-lh"). */
std::string lh_label_of(int vertex)
{
    const std::filesystem::path annotPath = executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data" / "subjects" / "sample" / "label" / "lh.aparc.annot";
    FreeSurferAnnotation annot;
    if (!FreeSurferAnnotation::read(annotPath, annot) || vertex >= annot.getLabelIds().size()) {
        return {};
    }
    const int id = annot.getLabelIds()(vertex);
    const FreeSurferColorTable table = annot.getColortable();
    const Eigen::VectorXi ids = table.getLabelIds();
    for (Eigen::Index i = 0; i < ids.size(); ++i) {
        if (ids(i) == id) {
            return table.getNames()[static_cast<std::size_t>(i)] + "-lh";
        }
    }
    return {};
}

/** The position of a vertex of the left white surface in mm (MRI surface RAS). */
Eigen::Vector3d lh_white_mm(int vertex)
{
    const std::filesystem::path surfPath = executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data" / "subjects" / "sample" / "surf" / "lh.white";
    FreeSurferSurface surf;
    if (!FreeSurferSurface::read(surfPath, surf, false) || vertex >= surf.rr().rows()) {
        return Eigen::Vector3d::Constant(NAN);
    }
    return surf.rr().row(vertex).transpose().cast<double>() * 1000.0;
}

Eigen::Vector3d vector_of(const JSONValue& array)
{
    const JSONArray& a = array.to_array();
    return {a[0].to_double(), a[1].to_double(), a[2].to_double()};
}

/** The estimates MNE-CPP writes; built with deterministic data so that the committed files stay the same. */
std::vector<std::pair<std::string, SourceEstimate>> written_estimates()
{
    std::vector<std::pair<std::string, SourceEstimate>> out;
    Eigen::MatrixXd data(5, 3);
    for (Eigen::Index r = 0; r < data.rows(); ++r) {
        for (Eigen::Index c = 0; c < data.cols(); ++c) {
            // One correctly rounded product, the same on every machine (no library function), so the files
            // written here are the committed ones byte for byte
            data(r, c) = static_cast<double>((7 * r) - (5 * c) + 3) * 1.5e-10;
        }
    }
    SourceEstimate surface(data, {VertexIndex(1), VertexIndex(10), VertexIndex(100), VertexIndex(2), VertexIndex(20)}, 0.0f, 0.004f);
    surface.nVerticesLh = 3;
    surface.subject = "sample";
    out.emplace_back("mnecpp_surface-stc.h5", surface);
    VolSourceEstimate volume(data.topRows(4), {VertexIndex(7), VertexIndex(8), VertexIndex(30), VertexIndex(31)}, -0.1f, 0.01f);
    out.emplace_back("mnecpp_volume-stc.h5", volume);
    Eigen::MatrixXd vec(6, 3);
    vec << data, data.topRows(1);
    SourceEstimate vector(vec, {VertexIndex(4), VertexIndex(9)}, 0.05f, 0.002f);
    vector.spaceSizes = {0, 2};
    vector.sourceSpaceType = SourceSpaceType::Surface;
    out.emplace_back("mnecpp_vector-stc.h5", vector);
    for (const char* name : {"vector-stc.h5", "volume-stc.h5", "mixed_unsorted-stc.h5"}) {
        out.emplace_back(std::format("mnecpp_roundtrip_{}", name), read_source_estimate_h5(kData / name).value());
    }
    return out;
}

/**
 * Row and column of the largest value, the first in column order as Eigen's maxCoeff(&row, &col); GCC 14 at -O3 takes
 * that one on a dynamic matrix for reading an uninitialised result (-Wmaybe-uninitialized).
 */
std::pair<Eigen::Index, Eigen::Index> largest_at(const Eigen::MatrixXd& m)
{
    Eigen::Index row = 0;
    Eigen::Index col = 0;
    for (Eigen::Index c = 0; c < m.cols(); ++c) {
        for (Eigen::Index r = 0; r < m.rows(); ++r) {
            if (m(r, c) > m(row, col)) {
                row = r;
                col = c;
            }
        }
    }
    return {row, col};
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestInvSourceEstimateH5Python
 *
 * @brief Tests MNE-CPP's source estimate files against MNE-Python.
 */
class TestInvSourceEstimateH5Python
{
public:
    void readsMNEPythonEstimates();
    void peakLandsOnSuperiorTemporalGyrus();
    void splitsMixedEstimates();
    void writesEstimatesMNEPythonReads();
    void refusesOtherFiles();
};

//=============================================================================================================

void TestInvSourceEstimateH5Python::readsMNEPythonEstimates()
{
    try {
        const JSONDocument oracle = load("stc_oracle.json");
        const JSONObject& estimates = oracle.object()["estimates"].to_object();
        MNE_COMPARE(estimates.size(), std::size_t{5});
        for (const auto& member : estimates) {
            const auto stc = read_source_estimate_h5(kData / member.key());
            MNE_VERIFY2(stc.has_value(), member.key().c_str());
            const std::string diff = check(*stc, member.value().to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
        }
        // MNE-Python 1.13.2 cannot read the mixed estimate with unsorted vertices; MNE-CPP reads it sorted
        MNE_VERIFY(oracle.object()["mne_python_unsorted_mixed"].to_string().find("must match") != std::string::npos);
        const SourceEstimate vector = read_source_estimate_h5(kData / "vector-stc.h5").value();
        MNE_COMPARE(vector.orientationType, SourceOrientation::Free);
        MNE_COMPARE(vector.nVerticesLh, 129);
        std::printf("MNE-Python's estimates (surface, vector, volume, mixed): data, vertices, times identical\n");
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestInvSourceEstimateH5Python::peakLandsOnSuperiorTemporalGyrus()
{
    try {
        const JSONDocument oracle = load("stc_oracle.json");
        const JSONObject& peak = oracle.object()["estimates"].to_object()["surface-stc.h5"].to_object()["peak"].to_object();
        const SourceEstimate stc = read_source_estimate_h5(kData / "surface-stc.h5").value();
        auto [row, col] = largest_at(stc.data.cwiseAbs());
        const int vertex = stc.vertices[static_cast<std::size_t>(row)].value();
        MNE_COMPARE(vertex, static_cast<int>(peak["vertex"].to_integer()));
        MNE_COMPARE(static_cast<std::int64_t>(row), peak["row"].to_integer());
        MNE_COMPARE(row < stc.nVerticesLh ? 0 : 1, static_cast<int>(peak["hemi"].to_integer()));
        MNE_COMPARE(static_cast<std::int64_t>(col), peak["time_index"].to_integer());
        MNE_COMPARE(stc.data(row, col), peak["value"].to_double());
        MNE_VERIFY(std::abs(stc.times[col] - peak["time"].to_double()) < 1e-6);
        const std::string label = lh_label_of(vertex);
        MNE_COMPARE(label, peak["label"].to_string());
        MNE_COMPARE(label, std::string("superiortemporal-lh"));
        const double distance = (lh_white_mm(vertex) - vector_of(peak["position_mm"])).norm();
        MNE_VERIFY2(distance < 1e-3, std::format("the peak is {} mm from MNE-Python's", distance).c_str());

        // The vector estimate of the same response peaks at the same vertex in the same label
        const JSONObject& magnitude = oracle.object()["estimates"].to_object()["vector-stc.h5"].to_object()["magnitude_peak"].to_object();
        const SourceEstimate vector = read_source_estimate_h5(kData / "vector-stc.h5").value();
        Eigen::MatrixXd norm(std::ssize(vector.vertices), vector.data.cols());
        for (Eigen::Index v = 0; v < norm.rows(); ++v) {
            norm.row(v) = vector.data.middleRows(3 * v, 3).colwise().norm();
        }
        std::tie(row, col) = largest_at(norm);
        MNE_COMPARE(vector.vertices[static_cast<std::size_t>(row)].value(), static_cast<int>(magnitude["vertex"].to_integer()));
        MNE_COMPARE(static_cast<std::int64_t>(col), magnitude["time_index"].to_integer());
        MNE_VERIFY(std::abs(norm(row, col) - magnitude["value"].to_double()) <= 1e-12 * magnitude["value"].to_double());
        MNE_COMPARE(lh_label_of(vector.vertices[static_cast<std::size_t>(row)].value()), magnitude["label"].to_string());
        std::printf("Auditory peak: vertex %d (%s) at %.1f ms, %.3f mm from MNE-Python's position\n", vertex, label.c_str(), 1000.0 * stc.times[col], distance);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestInvSourceEstimateH5Python::splitsMixedEstimates()
{
    try {
        const SourceEstimate read = read_source_estimate_h5(kData / "mixed-stc.h5").value();
        MNE_COMPARE(read.sourceSpaceType, SourceSpaceType::Mixed);
        const MixedSourceEstimate mixed(read.data, read.vertices, read.spaceSizes, read.tmin, read.tstep);
        const SourceEstimate surface = mixed.surface();
        const VolSourceEstimate volume = mixed.volume();
        MNE_COMPARE(surface.spaceSizes, (std::vector<int>{3, 2}));
        MNE_COMPARE(surface.nVerticesLh, 3);
        MNE_COMPARE(surface.vertices.back().value(), 9);
        MNE_VERIFY(surface.data == read.data.topRows(5));
        MNE_COMPARE(volume.spaceSizes, (std::vector<int>{4, 3}));
        MNE_COMPARE(volume.vertices.front().value(), 40);
        MNE_VERIFY(volume.data == read.data.bottomRows(7));
        MNE_COMPARE(volume.sourceSpaceType, SourceSpaceType::Volume);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestInvSourceEstimateH5Python::writesEstimatesMNEPythonReads()
{
    try {
        const TemporaryDirectory dir("test_inv_source_estimate_h5_python");
        const char* fixtures = std::getenv("MNE_CPP_STC_FIXTURE_DIR");
        const std::filesystem::path out = fixtures != nullptr ? std::filesystem::path(fixtures) : dir.path();
        const auto written = written_estimates();
        for (const auto& [name, stc] : written) {
            MNE_VERIFY2(write_source_estimate_h5(out / name, stc).has_value(), name.c_str());
        }
        // MNE-CPP still writes the committed files, and MNE-Python read from them what MNE-CPP holds
        const JSONDocument read = load("mnecpp_written_oracle.json");
        const JSONObject& estimates = read.object()["estimates"].to_object();
        MNE_COMPARE(estimates.size(), written.size());
        for (const auto& [name, stc] : written) {
            MNE_VERIFY2(read_file_bytes(out / name).value() == read_file_bytes(kData / name).value(), (name + ": the bytes changed; rerun make_stc_oracle.py --verify").c_str());
            MNE_VERIFY2(estimates.contains(name), name.c_str());
            SourceEstimate expected = stc;
            if (expected.spaceSizes.empty()) {
                expected.spaceSizes = expected.sourceSpaceType == SourceSpaceType::Volume ? std::vector<int>{4} : std::vector<int>{3, 2};
            }
            const std::string diff = check(expected, estimates[name].to_object());
            MNE_VERIFY2(diff.empty(), (name + ": " + diff).c_str());
            // And MNE-CPP reads its own file back
            const std::string again = check(read_source_estimate_h5(out / name).value(), estimates[name].to_object());
            MNE_VERIFY2(again.empty(), (name + " read back: " + again).c_str());
        }
        // The large surface estimate round-trips bit for bit through MNE-CPP
        const SourceEstimate surface = read_source_estimate_h5(kData / "surface-stc.h5").value();
        MNE_VERIFY(write_source_estimate_h5(dir.file_path("surface-stc.h5"), surface).has_value());
        const std::string diff = check(read_source_estimate_h5(dir.file_path("surface-stc.h5")).value(), load("stc_oracle.json").object()["estimates"].to_object()["surface-stc.h5"].to_object());
        MNE_VERIFY2(diff.empty(), diff.c_str());
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestInvSourceEstimateH5Python::refusesOtherFiles()
{
    try {
        const auto missing = read_source_estimate_h5(kData / "absent-stc.h5");
        MNE_VERIFY(!missing && missing.error().code == ErrorCode::Io);
        const auto notHdf5 = read_source_estimate_h5(kData / "make_stc_oracle.py");
        MNE_VERIFY(!notHdf5 && notHdf5.error().code == ErrorCode::Format);
        const TemporaryDirectory dir("test_inv_source_estimate_h5_python");
        SourceEstimate rows(Eigen::MatrixXd::Zero(3, 2), {VertexIndex(1), VertexIndex(2)}, 0.0f, 0.001f);
        const auto mismatch = write_source_estimate_h5(dir.file_path("rows-stc.h5"), rows);
        MNE_VERIFY(!mismatch && mismatch.error().code == ErrorCode::InvalidArgument);
        SourceEstimate surface(Eigen::MatrixXd::Zero(2, 2), {VertexIndex(1), VertexIndex(2)}, 0.0f, 0.001f);
        surface.sourceSpaceType = SourceSpaceType::Surface;
        const auto noHemispheres = write_source_estimate_h5(dir.file_path("surface-stc.h5"), surface);
        MNE_VERIFY(!noHemispheres && noHemispheres.error().code == ErrorCode::InvalidArgument);
        // A discrete estimate keeps its kind
        SourceEstimate discrete(Eigen::MatrixXd::Ones(2, 2), {VertexIndex(1), VertexIndex(2)}, 0.0f, 0.001f);
        discrete.sourceSpaceType = SourceSpaceType::Discrete;
        MNE_VERIFY(write_source_estimate_h5(dir.file_path("discrete-stc.h5"), discrete).has_value());
        MNE_VERIFY(read_source_estimate_h5(dir.file_path("discrete-stc.h5")).value().sourceSpaceType == SourceSpaceType::Discrete);
        MixedSourceEstimate empty;
        MNE_VERIFY(empty.sourceSpaceType == SourceSpaceType::Mixed && empty.data.size() == 0);

        // MNE-Python's estimate with one thing changed, as h5io would have written it
        int count = 0;
        const auto changed = [&](const std::function<void(H5ioValue&)>& change) {
            return read_source_estimate_h5(mne::test::h5io_variant(kData / "surface-stc.h5", "mnepython", dir.file_path(std::format("variant{}-stc.h5", count++)), change));
        };
        const auto code = [](const Expected<SourceEstimate>& read) {
            return read ? ErrorCode::NotFound : read.error().code;
        };
        const auto set = [](std::string key, H5ioValue value) {
            return [k = std::move(key), v = std::move(value)](H5ioValue& state) {
                state.insert(k, v);
            };
        };
        H5ioValue notArrays = H5ioValue::list();
        notArrays.append(H5ioValue::integer(1));
        H5ioValue strings = H5ioValue::list();
        strings.append(H5ioValue::array(HDF5Value::fromStrings({"a"}, {1})));
        MNE_COMPARE(code(changed([](H5ioValue& state) { state = H5ioValue::integer(1); })), ErrorCode::Format);
        MNE_COMPARE(code(changed([](H5ioValue& state) { state = mne::test::h5io_without(state, "tstep"); })), ErrorCode::Format);
        MNE_COMPARE(code(changed(set("vertices", notArrays))), ErrorCode::Format);
        MNE_COMPARE(code(changed(set("vertices", strings))), ErrorCode::Format);
        MNE_COMPARE(code(changed(set("vertices", H5ioValue::array(HDF5Value::fromStrings({"a"}, {1}))))), ErrorCode::Format);
        MNE_COMPARE(code(changed(set("data", H5ioValue::array(HDF5Value::fromComplex({{1.0, 1.0}}, {1, 1}))))), ErrorCode::Unsupported);
        MNE_COMPARE(code(changed(set("data", H5ioValue::matrix(Eigen::MatrixXd::Zero(3, 2))))), ErrorCode::Format);
        // MNE-Python before 0.21: the vertices of all source spaces in one array, of floats
        const auto older = changed([](H5ioValue& state) {
            std::vector<double> all;
            for (const H5ioValue& space : state.find("vertices")->elements()) {
                const std::vector<double> v = space.array().toDoubles().value_or(std::vector<double>());
                all.insert(all.end(), v.begin(), v.end());
            }
            const std::uint64_t n = all.size();
            state.insert("vertices", H5ioValue::array(HDF5Value::fromFloats(std::move(all), {n})));
        });
        MNE_VERIFY(older && older->spaceSizes.size() == 1 && older->vertices.size() == 7498);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

MNE_TEST_MAIN(TestInvSourceEstimateH5Python, MNE_TEST(readsMNEPythonEstimates), MNE_TEST(peakLandsOnSuperiorTemporalGyrus), MNE_TEST(splitsMixedEstimates), MNE_TEST(writesEstimatesMNEPythonReads), MNE_TEST(refusesOtherFiles))
