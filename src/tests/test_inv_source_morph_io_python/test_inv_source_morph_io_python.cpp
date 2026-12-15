//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_source_morph_io_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_source_morph, write_source_morph and SourceMorph::apply against MNE-Python 1.13.2.
 *
 * The expected values were generated with MNE-Python 1.13.2 and dipy 1.12.1 (data/make_morph_oracle.py,
 * morph_oracle.json): a surface morph of the sample data's auditory dSPM to fsaverage and a volume morph of a
 * 15 mm grid of the sample brain to fsaverage, saved by MNE-Python, what read_source_morph reads (matrices by
 * SHA-256, vertices, subjects) and MNE-Python's morph.apply: the values and where the peak lands (the left
 * superior temporal gyrus of fsaverage, by aparc on the surface and by aparc+aseg in the volume). The morphs
 * MNE-CPP writes were read back and applied by MNE-Python (make_morph_oracle.py --verify,
 * mnecpp_written_oracle.json).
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
#include <mne/fs/atlas_lookup.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/inv/morph/source_morph.h>
#include <mne/inv/morph/source_morph_io.h>
#include <mne/inv/source_estimate.h>
#include <mne/inv/source_estimate_h5.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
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
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

const std::filesystem::path kData = MORPH_TEST_DATA_DIR;

/** Morphed estimates agree with MNE-Python's to this fraction of their largest value (scipy and Eigen sum differently). */
constexpr double kTolerance = 1e-12;

JSONDocument load(const char* name)
{
    return JSONDocument::from_json(read_text_file(kData / name).value_or(std::string()));
}

/** The MNE sample data (MNE_DATA or resources/data), or an empty path. */
std::filesystem::path sample_data()
{
    std::vector<std::filesystem::path> candidates;
    if (const char* env = std::getenv("MNE_DATA"); env != nullptr && *env != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        candidates.emplace_back(std::filesystem::path(env) / "MNE-sample-data");
    }
    candidates.emplace_back(executable_dir() / ".." / "resources" / "data" / "MNE-sample-data");
    for (const auto& candidate : candidates) {
        if (std::filesystem::exists(candidate / "subjects" / "fsaverage" / "label" / "lh.aparc.annot")) {
            return candidate;
        }
    }
    return {};
}

/** SHA-256 of the dense matrix in C order, as numpy's little-endian float64. */
std::string dense_sha(const Eigen::SparseMatrix<double>& block)
{
    const Eigen::SparseMatrix<double, Eigen::RowMajor> csr(block);
    SHA256 sha;
    auto add = [&sha](double value) {
        const auto bits = std::bit_cast<std::uint64_t>(value);
        std::array<std::byte, 8> bytes{};
        for (std::size_t i = 0; i < 8; ++i) {
            bytes[i] = static_cast<std::byte>((bits >> (8 * i)) & 0xFF);
        }
        sha.update(bytes);
    };
    for (Eigen::Index r = 0; r < csr.rows(); ++r) {
        Eigen::Index next = 0;
        for (Eigen::SparseMatrix<double, Eigen::RowMajor>::InnerIterator it(csr, r); it; ++it) {
            for (; next < it.col(); ++next) {
                add(0.0);
            }
            add(it.value());
            next = it.col() + 1;
        }
        for (; next < csr.cols(); ++next) {
            add(0.0);
        }
    }
    std::string out;
    for (const std::byte b : sha.digest()) {
        out += std::format("{:02x}", static_cast<unsigned>(b));
    }
    return out;
}

std::vector<int> ints_of(const JSONValue& array)
{
    std::vector<int> out;
    for (const JSONValue& v : array.to_array()) {
        out.push_back(static_cast<int>(v.to_integer()));
    }
    return out;
}

std::vector<int> values_of(const std::vector<VertexIndex>& vertices)
{
    std::vector<int> out;
    for (const VertexIndex v : vertices) {
        out.push_back(v.value());
    }
    return out;
}

/** What MNE-Python read (an oracle entry) against a morph MNE-CPP holds; empty if they agree. */
std::string check_morph(const SourceMorph& m, const JSONObject& o)
{
    const SourceMorphSettings& s = m.settings();
    if (o["kind"].to_string() != s.kind || o["subject_from"].to_string() != s.subjectFrom || o["subject_to"].to_string() != s.subjectTo || o["xhemi"].to_bool() != s.xhemi) {
        return "kind, subjects or xhemi differ";
    }
    if (ints_of(o["vertices_from"]) != values_of(m.verticesFrom()) || ints_of(o["vertices_to"]) != values_of(m.verticesTo()) || ints_of(o["space_sizes_from"]) != m.spaceSizesFrom() || ints_of(o["space_sizes_to"]) != m.spaceSizesTo()) {
        return "vertices or source spaces differ";
    }
    if ((o["spacing"].is_null() ? -1 : o["spacing"].to_integer()) != s.spacing.value_or(-1)) {
        return "spacing differs";
    }
    const JSONObject& matrix = o["matrices"].to_array()[0].to_object();
    if (dense_sha(m.matrix()) != matrix["sha256"].to_string() || m.matrix().nonZeros() != matrix["nnz"].to_integer()) {
        return "the morph matrix differs";
    }
    if (s.kind == "volume") {
        if (ints_of(o["points_from"]) != s.volumePointsFrom || ints_of(o["shape"]) != std::vector<int>{s.shape[0], s.shape[1], s.shape[2]} || !s.zooms || (*s.zooms)[0] != o["zooms"].to_array()[0].to_double()) {
            return "the volume grid differs";
        }
        const JSONArray& affine = o["affine"].to_array();
        for (int k = 0; k < 16; ++k) {
            if (s.affine(k / 4, k % 4) != affine[static_cast<std::size_t>(k)].to_double()) {
                return "the affine differs";
            }
        }
    }
    return {};
}

SourceEstimate applied(const SourceMorph& m)
{
    const SourceEstimate stc = read_source_estimate_h5(kData / (m.settings().kind == "surface" ? "sample-stc.h5" : "volume-stc.h5")).value();
    return m.apply(stc);
}

/** The row and column of the largest absolute value, the first in C order (as numpy's argmax). */
std::pair<Eigen::Index, Eigen::Index> argmax(const Eigen::MatrixXd& data)
{
    Eigen::Index row = 0;
    Eigen::Index col = 0;
    for (Eigen::Index r = 0; r < data.rows(); ++r) {
        for (Eigen::Index c = 0; c < data.cols(); ++c) {
            if (std::abs(data(r, c)) > std::abs(data(row, col))) {
                row = r;
                col = c;
            }
        }
    }
    return {row, col};
}

/** MNE-CPP's morph.apply against MNE-Python's (an "applied" oracle entry); empty if they agree. */
std::string check_applied(const SourceMorph& m, const JSONObject& a, double& largest)
{
    const SourceEstimate stc = applied(m);
    const JSONArray& expected = a["data"].to_array();
    if (stc.data.size() != std::ssize(expected) || stc.subject != a["subject"].to_string()) {
        return "the morphed estimate differs in shape or subject";
    }
    double scale = 0.0;
    double error = 0.0;
    for (Eigen::Index r = 0; r < stc.data.rows(); ++r) {
        for (Eigen::Index c = 0; c < stc.data.cols(); ++c) {
            const double e = expected[static_cast<std::size_t>(r * stc.data.cols() + c)].to_double();
            scale = std::max(scale, std::abs(e));
            error = std::max(error, std::abs(stc.data(r, c) - e));
        }
    }
    error /= scale;
    largest = std::max(largest, error);
    if (error > kTolerance) {
        return std::format("the morphed estimate differs by {:.3g}", error);
    }
    const auto [row, col] = argmax(stc.data);
    const JSONObject& peak = a["peak"].to_object();
    if (row != peak["row"].to_integer() || col != peak["time_index"].to_integer() || stc.vertices[static_cast<std::size_t>(row)].value() != peak["vertex"].to_integer()) {
        return std::format("the peak is at vertex {} (sample {}) instead of {}", stc.vertices[static_cast<std::size_t>(row)].value(), col, peak["vertex"].to_integer());
    }
    if (m.settings().kind == "volume") {
        // Volume vertices count the voxels of the destination grid x fastest
        const SourceMorphSettings& s = m.settings();
        const int vertex = stc.vertices[static_cast<std::size_t>(row)].value();
        const Eigen::Vector4d voxel(vertex % s.shape[0], (vertex / s.shape[0]) % s.shape[1], vertex / (s.shape[0] * s.shape[1]), 1.0);
        const Eigen::Vector3d position = (s.affine * voxel).head<3>();
        const JSONArray& p = peak["position_mm"].to_array();
        if ((position - Eigen::Vector3d(p[0].to_double(), p[1].to_double(), p[2].to_double())).norm() > 1e-9) {
            return "the peak voxel lies elsewhere";
        }
    }
    return {};
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestInvSourceMorphIOPython
 *
 * @brief Tests MNE-CPP's source morph files against MNE-Python.
 */
class TestInvSourceMorphIOPython
{
public:
    void readsAndAppliesMNEPythonMorphs();
    void peaksLandOnFsaverageSuperiorTemporalGyrus();
    void writesMorphsMNEPythonReads();
    void refusesOtherFiles();
};

//=============================================================================================================

void TestInvSourceMorphIOPython::readsAndAppliesMNEPythonMorphs()
{
    try {
        const JSONDocument oracle = load("morph_oracle.json");
        const JSONObject& morphs = oracle.object()["morphs"].to_object();
        MNE_COMPARE(morphs.size(), std::size_t{2});
        double largest = 0.0;
        for (const auto& member : morphs) {
            const SourceMorph m = read_source_morph(kData / member.key()).value();
            std::string diff = check_morph(m, member.value().to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
            diff = check_applied(m, member.value().to_object()["applied"].to_object(), largest);
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
        }
        // A vector estimate is morphed orientation by orientation
        const SourceMorph surface = read_source_morph(kData / "surface-morph.h5").value();
        SourceEstimate scalar = read_source_estimate_h5(kData / "sample-stc.h5").value();
        SourceEstimate vector = scalar;
        vector.data.resize(3 * scalar.data.rows(), scalar.data.cols());
        for (Eigen::Index v = 0; v < scalar.data.rows(); ++v) {
            vector.data.row(3 * v) = scalar.data.row(v);
            vector.data.row(3 * v + 1) = -2.0 * scalar.data.row(v);
            vector.data.row(3 * v + 2) = 0.5 * scalar.data.row(v);
        }
        const SourceEstimate morphedScalar = surface.apply(scalar);
        const SourceEstimate morphedVector = surface.apply(vector);
        MNE_COMPARE(morphedVector.data.rows(), 3 * morphedScalar.data.rows());
        Eigen::MatrixXd y(morphedScalar.data.rows(), morphedScalar.data.cols());
        for (Eigen::Index v = 0; v < y.rows(); ++v) {
            y.row(v) = morphedVector.data.row(3 * v + 1);
        }
        MNE_VERIFY(y.isApprox(-2.0 * morphedScalar.data));
        std::printf("MNE-Python's surface and volume morphs: matrices identical, morphed estimates within %.3g\n", largest);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestInvSourceMorphIOPython::peaksLandOnFsaverageSuperiorTemporalGyrus()
{
    try {
        const std::filesystem::path sample = sample_data();
        if (sample.empty()) {
            MNE_SKIP("the fsaverage subject of the MNE sample data is missing");
        }
        const std::filesystem::path fsaverage = sample / "subjects" / "fsaverage";
        const JSONDocument oracle = load("morph_oracle.json");
        const JSONObject& surfacePeak = oracle.object()["morphs"].to_object()["surface-morph.h5"].to_object()["applied"].to_object()["peak"].to_object();
        const SourceMorph surface = read_source_morph(kData / "surface-morph.h5").value();
        const SourceEstimate morphed = applied(surface);
        const auto [row, col] = argmax(morphed.data);
        const int vertex = morphed.vertices[static_cast<std::size_t>(row)].value();
        MNE_COMPARE(row < morphed.nVerticesLh ? 0 : 1, 0);
        FreeSurferAnnotation annot;
        MNE_VERIFY(FreeSurferAnnotation::read(fsaverage / "label" / "lh.aparc.annot", annot));
        const int id = annot.getLabelIds()(vertex);
        std::string label;
        const Eigen::VectorXi ids = annot.getColortable().getLabelIds();
        for (Eigen::Index i = 0; i < ids.size(); ++i) {
            if (ids(i) == id) {
                label = annot.getColortable().getNames()[static_cast<std::size_t>(i)] + "-lh";
            }
        }
        MNE_COMPARE(label, std::string(surfacePeak["label"].to_string()));
        MNE_COMPARE(label, std::string("superiortemporal-lh"));
        FreeSurferSurface white;
        MNE_VERIFY(FreeSurferSurface::read(fsaverage / "surf" / "lh.white", white, false));
        const JSONArray& p = surfacePeak["position_mm"].to_array();
        const double distance = (white.rr().row(vertex).transpose().cast<double>() * 1000.0 - Eigen::Vector3d(p[0].to_double(), p[1].to_double(), p[2].to_double())).norm();
        MNE_VERIFY2(distance < 1e-3, std::format("the surface peak is {} mm from MNE-Python's", distance).c_str());

        // The volume morph moves the sample's auditory source into fsaverage's superior temporal cortex
        const JSONObject& volumePeak = oracle.object()["morphs"].to_object()["volume-morph.h5"].to_object()["applied"].to_object()["peak"].to_object();
        AtlasLookup atlas;
        MNE_VERIFY(atlas.load(fsaverage / "mri" / "aparc+aseg.mgz"));
        const JSONArray& q = volumePeak["position_mm"].to_array();
        const std::string region = atlas.label_at_ras(Eigen::Vector3f(static_cast<float>(q[0].to_double()), static_cast<float>(q[1].to_double()), static_cast<float>(q[2].to_double())));
        MNE_COMPARE(region, std::string(volumePeak["aparc_aseg"].to_string()));
        MNE_COMPARE(region, std::string("ctx-lh-superiortemporal"));
        std::printf("Morphed peaks on fsaverage: surface vertex %d (%s), volume voxel at (%.0f, %.0f, %.0f) mm (%s)\n", vertex, label.c_str(), q[0].to_double(), q[1].to_double(), q[2].to_double(), region.c_str());
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestInvSourceMorphIOPython::writesMorphsMNEPythonReads()
{
    try {
        const TemporaryDirectory dir("test_inv_source_morph_io_python");
        const char* fixtures = std::getenv("MNE_CPP_MORPH_FIXTURE_DIR");
        const std::filesystem::path out = fixtures != nullptr ? std::filesystem::path(fixtures) : dir.path();
        const std::vector<std::string> names = {"surface-morph.h5", "volume-morph.h5"};
        for (const std::string& name : names) {
            MNE_VERIFY2(write_source_morph(out / ("mnecpp_" + name), read_source_morph(kData / name).value()).has_value(), name.c_str());
        }
        // MNE-CPP still writes the committed files; MNE-Python reads from them what MNE-CPP holds and morphs as
        // MNE-CPP does
        const JSONDocument written = load("mnecpp_written_oracle.json");
        const JSONObject& morphs = written.object()["morphs"].to_object();
        MNE_COMPARE(morphs.size(), names.size());
        double largest = 0.0;
        for (const std::string& name : names) {
            const std::string file = "mnecpp_" + name;
            MNE_VERIFY2(read_file_bytes(out / file).value() == read_file_bytes(kData / file).value(), (file + ": the bytes changed; rerun make_morph_oracle.py --verify").c_str());
            const SourceMorph m = read_source_morph(out / file).value();
            std::string diff = check_morph(m, morphs[file].to_object());
            MNE_VERIFY2(diff.empty(), (file + ": " + diff).c_str());
            diff = check_applied(m, morphs[file].to_object()["applied"].to_object(), largest);
            MNE_VERIFY2(diff.empty(), (file + ": " + diff).c_str());
        }
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestInvSourceMorphIOPython::refusesOtherFiles()
{
    try {
        const auto stc = read_source_morph(kData / "sample-stc.h5");
        MNE_VERIFY(!stc && stc.error().code == ErrorCode::NotFound);
        const auto missing = read_source_morph(kData / "absent-morph.h5");
        MNE_VERIFY(!missing && missing.error().code == ErrorCode::Io);
        const TemporaryDirectory dir("test_inv_source_morph_io_python");
        const auto unknown = write_source_morph(dir.file_path("empty-morph.h5"), SourceMorph());
        MNE_VERIFY(!unknown && unknown.error().code == ErrorCode::InvalidArgument);
        // An estimate on other vertices is refused, as MNE-Python's _check_vertices_match
        const SourceMorph surface = read_source_morph(kData / "surface-morph.h5").value();
        SourceEstimate other = read_source_estimate_h5(kData / "sample-stc.h5").value();
        other.vertices.front() = VertexIndex(other.vertices.front().value() + 1);
        MNE_VERIFY(surface.apply(other).data.size() == 0);

        // MNE-Python's morphs with one thing changed, as h5io would have written them
        int count = 0;
        const auto changed = [&](const std::string& source, const std::function<void(H5ioValue&)>& change) {
            return read_source_morph(mne::test::h5io_variant(kData / source, "h5io", dir.file_path(std::format("variant{}-morph.h5", count++)), change));
        };
        const auto code = [](const Expected<SourceMorph>& read) {
            return read ? ErrorCode::NotFound : read.error().code;
        };
        const auto set = [](std::string key, H5ioValue value) {
            return [k = std::move(key), v = std::move(value)](H5ioValue& state) {
                state.insert(k, v);
            };
        };
        const auto drop = [](std::string key) {
            return [k = std::move(key)](H5ioValue& state) {
                state = mne::test::h5io_without(state, k);
            };
        };
        const auto ints = [](std::vector<std::int64_t> v) {
            const std::uint64_t n = v.size();
            return HDF5Value::fromIntegers(std::move(v), {n});
        };
        const H5ioValue broken = H5ioValue::sparse("csr_matrix", 2, 2, HDF5Value::fromFloats({1}, {1}), ints({0}), ints({0, 1}));
        const H5ioValue small = H5ioValue::sparse("csr_matrix", 2, 2, HDF5Value::fromFloats({1}, {1}), ints({0}), ints({0, 1, 1}));
        MNE_COMPARE(code(changed("surface-morph.h5", drop("kind"))), ErrorCode::Format);
        MNE_COMPARE(code(changed("surface-morph.h5", set("kind", H5ioValue::string("sphere")))), ErrorCode::Format);
        MNE_COMPARE(code(changed("surface-morph.h5", drop("morph_mat"))), ErrorCode::Format);
        MNE_COMPARE(code(changed("surface-morph.h5", set("morph_mat", broken))), ErrorCode::Format);
        MNE_COMPARE(code(changed("surface-morph.h5", set("morph_mat", small))), ErrorCode::Format);
        MNE_COMPARE(code(changed("volume-morph.h5", drop("vol_morph_mat"))), ErrorCode::Unsupported);
        MNE_COMPARE(code(changed("volume-morph.h5", set("vol_morph_mat", H5ioValue::integer(1)))), ErrorCode::Format);
        MNE_COMPARE(code(changed("volume-morph.h5", set("vol_morph_mat", broken))), ErrorCode::Format);
        // Files of older MNE-Python: the destination vertices in one array, numbers as arrays
        const auto older = changed("surface-morph.h5", [](H5ioValue& state) {
            std::vector<std::int64_t> all;
            for (const H5ioValue& space : state.find("vertices_to")->elements()) {
                for (const double v : space.array().toDoubles().value_or(std::vector<double>())) {
                    all.push_back(static_cast<std::int64_t>(v));
                }
            }
            const std::uint64_t n = all.size();
            state.insert("vertices_to", H5ioValue::array(HDF5Value::fromIntegers(std::move(all), {n})));
            state.insert("niter_affine", H5ioValue::array(HDF5Value::fromIntegers({50, 20}, {2})));
            state.insert("zooms", H5ioValue::array(HDF5Value::fromFloats({5, 5, 5}, {3})));
        });
        MNE_VERIFY(older && older->nVerticesTo() == 1284 && older->settings().niterAffine == std::vector<int>({50, 20}) && older->settings().zooms.has_value());
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

MNE_TEST_MAIN(TestInvSourceMorphIOPython, MNE_TEST(readsAndAppliesMNEPythonMorphs), MNE_TEST(peaksLandOnFsaverageSuperiorTemporalGyrus), MNE_TEST(writesMorphsMNEPythonReads), MNE_TEST(refusesOtherFiles))
