//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_beamformer_io_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_beamformer and write_beamformer against MNE-Python 1.13.2.
 *
 * The expected values were generated with MNE-Python 1.13.2 (data/make_beamformer_oracle.py,
 * beamformer_oracle.json): LCMV (max-power and vector) and DICS filters of the auditory response of the MNE
 * sample data on the temporal gradiometers and the sources of both Heschl's gyri, saved by MNE-Python, what
 * read_beamformer reads from them (weights, whitener and projector bit for bit by SHA-256, channels, vertices,
 * options), MNE-Python's apply_lcmv of the evoked response and apply_dics_csd of the CSD, and where their peaks
 * land (vertex, hemisphere, time, aparc label). The filters MNE-CPP writes were read back and applied by
 * MNE-Python (make_beamformer_oracle.py --verify, mnecpp_written_oracle.json).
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
#include <mne/core/evoked.h>
#include <mne/dsp/tfr/cross_spectral_density.h>
#include <mne/dsp/tfr/tfr_io.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/inv/beamformer/beamformer.h>
#include <mne/inv/beamformer/beamformer_io.h>
#include <mne/inv/beamformer/dics.h>
#include <mne/inv/beamformer/lcmv.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <bit>
#include <cmath>
#include <complex>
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

const std::filesystem::path kData = BEAMFORMER_TEST_DATA_DIR;

/** Estimates agree with MNE-Python's to this fraction of their largest value (BLAS and Eigen sum differently). */
constexpr double kTolerance = 1e-10;

JSONDocument load(const char* name)
{
    return JSONDocument::from_json(read_text_file(kData / name).value_or(std::string()));
}

std::string sha_of(const std::vector<Eigen::MatrixXd>& matrices)
{
    SHA256 sha;
    for (const Eigen::MatrixXd& m : matrices) {
        for (Eigen::Index r = 0; r < m.rows(); ++r) {
            for (Eigen::Index c = 0; c < m.cols(); ++c) {
                const auto bits = std::bit_cast<std::uint64_t>(m(r, c));
                std::array<std::byte, 8> bytes{};
                for (std::size_t i = 0; i < 8; ++i) {
                    bytes[i] = static_cast<std::byte>((bits >> (8 * i)) & 0xFF);
                }
                sha.update(bytes);
            }
        }
    }
    std::string out;
    for (const std::byte b : sha.digest()) {
        out += std::format("{:02x}", static_cast<unsigned>(b));
    }
    return out;
}

const char* name_of(BeamformerPickOri ori)
{
    switch (ori) {
        case BeamformerPickOri::Normal:
            return "normal";
        case BeamformerPickOri::MaxPower:
            return "max-power";
        case BeamformerPickOri::Vector:
            return "vector";
        default:
            return "";
    }
}

const char* name_of(BeamformerWeightNorm norm)
{
    switch (norm) {
        case BeamformerWeightNorm::UnitNoiseGain:
            return "unit-noise-gain";
        case BeamformerWeightNorm::NAI:
            return "nai";
        case BeamformerWeightNorm::UnitNoiseGainInv:
            return "unit-noise-gain-invariant";
        default:
            return "";
    }
}

/** The aparc label of a vertex, as MNE-Python names it ("transversetemporal-rh"). */
std::string label_of(int hemi, int vertex)
{
    const char* h = hemi == 0 ? "lh" : "rh";
    const std::filesystem::path path = executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data" / "subjects" / "sample" / "label" / std::format("{}.aparc.annot", h);
    FreeSurferAnnotation annot;
    if (!FreeSurferAnnotation::read(path, annot) || vertex >= annot.getLabelIds().size()) {
        return {};
    }
    const int id = annot.getLabelIds()(vertex);
    const FreeSurferColorTable table = annot.getColortable();
    const Eigen::VectorXi ids = table.getLabelIds();
    for (Eigen::Index i = 0; i < ids.size(); ++i) {
        if (ids(i) == id) {
            return std::format("{}-{}", table.getNames()[static_cast<std::size_t>(i)], h);
        }
    }
    return {};
}

/** What MNE-Python read (an oracle entry) against a filter MNE-CPP holds; empty if they agree. */
std::string check_filter(const Beamformer& f, const JSONObject& o)
{
    if (o["kind"].to_string() != f.kind || o["pick_ori"].to_string("") != name_of(f.pickOri) || o["weight_norm"].to_string("") != name_of(f.weightNorm) || o["inversion"].to_string() != (f.inversion == BeamformerInversion::Single ? "single" : "matrix") || o["is_free_ori"].to_bool() != f.isFreOri || o["n_sources"].to_integer() != f.nSourcesTotal || o["src_type"].to_string() != f.srcType || o["subject"].to_string() != f.subject) {
        return "kind, options or sources differ";
    }
    if (f.kind == "LCMV" && o["rank"].to_integer() != f.rank) {
        return "rank differs";
    }
    std::vector<std::string> names;
    for (const JSONValue& n : o["ch_names"].to_array()) {
        names.emplace_back(n.to_string());
    }
    std::vector<int> vertices;
    for (const JSONValue& v : o["vertices"].to_array()) {
        vertices.push_back(static_cast<int>(v.to_integer()));
    }
    std::vector<int> mine;
    for (const VertexIndex v : f.vertices) {
        mine.push_back(v.value());
    }
    std::vector<int> sizes;
    for (const JSONValue& v : o["space_sizes"].to_array()) {
        sizes.push_back(static_cast<int>(v.to_integer()));
    }
    if (names != f.chNames || vertices != mine || sizes != f.spaceSizes) {
        return "channels, vertices or source spaces differ";
    }
    if (sha_of(f.weights) != o["weights"].to_object()["sha256"].to_string() || sha_of({f.whitener}) != o["whitener"].to_object()["sha256"].to_string() || sha_of({f.proj}) != o["proj"].to_object()["sha256"].to_string()) {
        return "weights, whitener or proj differ";
    }
    const JSONArray& nn = o["source_nn"].to_object()["data"].to_array();
    if (f.sourceNn.size() != std::ssize(nn)) {
        return "source_nn differs";
    }
    for (Eigen::Index i = 0; i < f.sourceNn.size(); ++i) {
        if (f.sourceNn(i / 3, i % 3) != static_cast<float>(nn[static_cast<std::size_t>(i)].to_double())) {
            return "source_nn differs";
        }
    }
    if (o.contains("max_power_ori") && sha_of({f.maxPowerOri}) != o["max_power_ori"].to_object()["sha256"].to_string()) {
        return "max_power_ori differs";
    }
    return {};
}

/** The estimate of MNE-CPP's apply_lcmv / apply_dics_csd in MNE-Python's C order (x, y, z rows of a vector one). */
Eigen::MatrixXd applied(const Beamformer& f)
{
    if (f.kind == "LCMV") {
        return LCMV::applyLCMV(read_evoked(kData / "evoked-ave.fif").value(), f).data;
    }
    const CrossSpectralDensity csd = read_csd(kData / "csd.h5").value();
    // MNE-Python's power is real(trace(W C W^H)), for real weights W Re(C) W^T
    std::vector<Eigen::MatrixXd> real;
    for (const Eigen::MatrixXcd& m : csd.csdByFreq) {
        real.push_back(m.real());
    }
    return DICS::applyDICSCsd(real, csd.vecFreqs, f).data;
}

/** MNE-CPP's application of a filter against MNE-Python's (an "applied" oracle entry); empty if they agree. */
std::string check_applied(const Beamformer& f, const JSONObject& a, double& largest)
{
    const Eigen::MatrixXd data = applied(f);
    const JSONArray& expected = a["data"].to_array();
    if (data.size() != std::ssize(expected)) {
        return std::format("the estimate has {} values instead of {}", data.size(), expected.size());
    }
    double scale = 0.0;
    double error = 0.0;
    for (Eigen::Index r = 0; r < data.rows(); ++r) {
        for (Eigen::Index c = 0; c < data.cols(); ++c) {
            const double e = expected[static_cast<std::size_t>(r * data.cols() + c)].to_double();
            scale = std::max(scale, std::abs(e));
            error = std::max(error, std::abs(data(r, c) - e));
        }
    }
    error /= scale;
    largest = std::max(largest, error);
    if (error > kTolerance) {
        return std::format("the estimate differs by {:.3g}", error);
    }
    // Where the peak lands
    const Eigen::Index nOrient = data.rows() / static_cast<Eigen::Index>(f.vertices.size());
    Eigen::MatrixXd magnitude(static_cast<Eigen::Index>(f.vertices.size()), data.cols());
    for (Eigen::Index v = 0; v < magnitude.rows(); ++v) {
        magnitude.row(v) = data.middleRows(v * nOrient, nOrient).colwise().norm();
    }
    Eigen::Index row = 0;
    Eigen::Index col = 0;
    for (Eigen::Index r = 0; r < magnitude.rows(); ++r) {
        for (Eigen::Index c = 0; c < magnitude.cols(); ++c) {
            if (magnitude(r, c) > magnitude(row, col)) {
                row = r;
                col = c;
            }
        }
    }
    const JSONObject& peak = a["peak"].to_object();
    const int hemi = row < f.nVerticesLh ? 0 : 1;
    const int vertex = f.vertices[static_cast<std::size_t>(row)].value();
    if (row != peak["row"].to_integer() || col != peak["time_index"].to_integer() || vertex != peak["vertex"].to_integer() || hemi != peak["hemi"].to_integer()) {
        return std::format("the peak is at vertex {} (hemisphere {}, sample {}) instead of {}", vertex, hemi, col, peak["vertex"].to_integer());
    }
    const std::string label = label_of(hemi, vertex);
    return label == peak["label"].to_string() ? std::string() : std::format("the peak is in {} instead of {}", label, peak["label"].to_string());
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestInvBeamformerIOPython
 *
 * @brief Tests MNE-CPP's beamformer files against MNE-Python.
 */
class TestInvBeamformerIOPython
{
public:
    void readsAndAppliesMNEPythonFilters();
    void writesFiltersMNEPythonReads();
    void refusesOtherFiles();
};

//=============================================================================================================

void TestInvBeamformerIOPython::readsAndAppliesMNEPythonFilters()
{
    try {
        const JSONDocument oracle = load("beamformer_oracle.json");
        const JSONObject& filters = oracle.object()["filters"].to_object();
        MNE_COMPARE(filters.size(), std::size_t{3});
        double largest = 0.0;
        for (const auto& member : filters) {
            const Beamformer f = read_beamformer(kData / member.key()).value();
            std::string diff = check_filter(f, member.value().to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
            diff = check_applied(f, member.value().to_object()["applied"].to_object(), largest);
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
        }
        const JSONObject& peak = filters["lcmv-lcmv.h5"].to_object()["applied"].to_object()["peak"].to_object();
        MNE_COMPARE(peak["label"].to_string(), std::string("transversetemporal-rh"));
        std::printf("MNE-Python's LCMV and DICS filters: identical; estimates within %.3g, the LCMV peak at vertex %lld of %s\n", largest, static_cast<long long>(peak["vertex"].to_integer()), std::string(peak["label"].to_string()).c_str());
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestInvBeamformerIOPython::writesFiltersMNEPythonReads()
{
    try {
        const TemporaryDirectory dir("test_inv_beamformer_io_python");
        const char* fixtures = std::getenv("MNE_CPP_BEAMFORMER_FIXTURE_DIR");
        const std::filesystem::path out = fixtures != nullptr ? std::filesystem::path(fixtures) : dir.path();
        const std::vector<std::string> names = {"lcmv-lcmv.h5", "lcmv_vector-lcmv.h5", "dics-dics.h5"};
        for (const std::string& name : names) {
            MNE_VERIFY2(write_beamformer(out / ("mnecpp_" + name), read_beamformer(kData / name).value()).has_value(), name.c_str());
        }
        // MNE-CPP still writes the committed files; MNE-Python reads from them what MNE-CPP holds and applies them
        // as MNE-CPP does
        const JSONDocument written = load("mnecpp_written_oracle.json");
        const JSONObject& filters = written.object()["filters"].to_object();
        MNE_COMPARE(filters.size(), names.size());
        double largest = 0.0;
        for (const std::string& name : names) {
            const std::string file = "mnecpp_" + name;
            MNE_VERIFY2(read_file_bytes(out / file).value() == read_file_bytes(kData / file).value(), (file + ": the bytes changed; rerun make_beamformer_oracle.py --verify").c_str());
            const Beamformer f = read_beamformer(out / file).value();
            std::string diff = check_filter(f, filters[file].to_object());
            MNE_VERIFY2(diff.empty(), (file + ": " + diff).c_str());
            diff = check_applied(f, filters[file].to_object()["applied"].to_object(), largest);
            MNE_VERIFY2(diff.empty(), (file + ": " + diff).c_str());
        }
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestInvBeamformerIOPython::refusesOtherFiles()
{
    try {
        const auto csd = read_beamformer(kData / "csd.h5");
        MNE_VERIFY(!csd && csd.error().code == ErrorCode::NotFound);
        const auto missing = read_beamformer(kData / "absent-lcmv.h5");
        MNE_VERIFY(!missing && missing.error().code == ErrorCode::Io);
        const TemporaryDirectory dir("test_inv_beamformer_io_python");
        Beamformer f = read_beamformer(kData / "lcmv-lcmv.h5").value();
        f.chNames.pop_back();
        const auto mismatch = write_beamformer(dir.file_path("bad-lcmv.h5"), f);
        MNE_VERIFY(!mismatch && mismatch.error().code == ErrorCode::InvalidArgument);
        Beamformer noKind = read_beamformer(kData / "lcmv-lcmv.h5").value();
        noKind.kind = "MNE";
        MNE_COMPARE(write_beamformer(dir.file_path("kind-lcmv.h5"), noKind).error().code, ErrorCode::InvalidArgument);
        Beamformer spaces = read_beamformer(kData / "lcmv-lcmv.h5").value();
        spaces.spaceSizes = {1};
        MNE_COMPARE(write_beamformer(dir.file_path("spaces-lcmv.h5"), spaces).error().code, ErrorCode::InvalidArgument);
        // The source spaces from the left hemisphere's count, or one space, when the filter has no sizes
        spaces.spaceSizes.clear();
        MNE_VERIFY(write_beamformer(dir.file_path("lh-lcmv.h5"), spaces).has_value());
        spaces.nVerticesLh = -1;
        MNE_VERIFY(write_beamformer(dir.file_path("one-lcmv.h5"), spaces).has_value());
        MNE_COMPARE(read_beamformer(dir.file_path("one-lcmv.h5")).value().spaceSizes.size(), std::size_t{1});

        // MNE-Python's filter with one thing changed, as h5io would have written it
        int count = 0;
        const auto changed = [&](const std::string& source, const std::function<void(H5ioValue&)>& change) {
            const auto read = read_beamformer(mne::test::h5io_variant(kData / source, "mnepython", dir.file_path(std::format("variant{}-lcmv.h5", count++)), change));
            return read ? ErrorCode::NotFound : read.error().code;
        };
        const auto set = [](std::string key, H5ioValue value) {
            return [k = std::move(key), v = std::move(value)](H5ioValue& state) {
                state.insert(k, v);
            };
        };
        MNE_COMPARE(changed("lcmv-lcmv.h5", [](H5ioValue& state) { state = mne::test::h5io_without(state, "weights"); }), ErrorCode::Format);
        MNE_COMPARE(changed("lcmv-lcmv.h5", set("weights", H5ioValue::integer(1))), ErrorCode::Format);
        MNE_COMPARE(changed("lcmv-lcmv.h5", set("weights", H5ioValue::array(HDF5Value::fromStrings({"a"}, {1})))), ErrorCode::Format);
        MNE_COMPARE(changed("lcmv-lcmv.h5", set("weights", H5ioValue::array(HDF5Value::fromComplex({{1.0, 1.0}}, {1, 1})))), ErrorCode::Format);
        MNE_COMPARE(changed("lcmv-lcmv.h5", set("whitener", H5ioValue::array(HDF5Value::fromComplex({{1.0, 1.0}}, {1, 1})))), ErrorCode::Unsupported);
        // Complex weights, as MNE-Python's default LCMV (pick_ori="max-power", weight_norm="unit-noise-gain-invariant")
        // stores them (IN-006): read with their metadata, exactly, but not applied - MNE-CPP's filters are real
        {
            const Beamformer real = read_beamformer(kData / "lcmv-lcmv.h5").value();
            const Eigen::MatrixXd& w = real.weights.front();
            std::vector<std::complex<double>> values;
            std::vector<std::complex<double>> orientations;
            for (Eigen::Index r = 0; r < w.rows(); ++r) {
                for (Eigen::Index c = 0; c < w.cols(); ++c) {
                    values.emplace_back(w(r, c), 0.5 * w(r, c) + static_cast<double>(r));
                }
                for (int k = 0; k < 3; ++k) {
                    orientations.emplace_back(k == 0 ? 1.0 : 0.0, 0.25);
                }
            }
            const auto complex = read_beamformer(mne::test::h5io_variant(kData / "lcmv-lcmv.h5", "mnepython", dir.file_path("complex-lcmv.h5"), [&](H5ioValue& state) {
                state.insert("weights", H5ioValue::array(HDF5Value::fromComplex(values, {static_cast<std::uint64_t>(w.rows()), static_cast<std::uint64_t>(w.cols())})));
                state.insert("max_power_ori", H5ioValue::array(HDF5Value::fromComplex(orientations, {static_cast<std::uint64_t>(w.rows()), 3})));
            }));
            MNE_VERIFY2(complex.has_value(), complex ? "" : complex.error().what());
            MNE_VERIFY(complex->weights.empty() && complex->complexWeights.size() == 1 && !complex->isValid());
            MNE_COMPARE(complex->nChannels(), static_cast<int>(w.cols()));
            MNE_COMPARE(complex->nSources(), real.nSources());
            MNE_VERIFY((complex->complexWeights.front().real() - w).cwiseAbs().maxCoeff() == 0.0);
            MNE_VERIFY((complex->complexWeights.front().imag() - 0.5 * w - Eigen::VectorXd::LinSpaced(w.rows(), 0.0, static_cast<double>(w.rows() - 1)).replicate(1, w.cols())).cwiseAbs().maxCoeff() < 1e-12);
            MNE_VERIFY(complex->maxPowerOri.size() == 0);
            MNE_VERIFY(complex->pickOri == real.pickOri && complex->weightNorm == real.weightNorm && complex->chNames == real.chNames);
        }
        MNE_COMPARE(changed("lcmv-lcmv.h5", set("weights", H5ioValue::matrix(Eigen::MatrixXd::Zero(42, 3)))), ErrorCode::Format);
        MNE_COMPARE(changed("lcmv-lcmv.h5", set("weights", H5ioValue::matrix(Eigen::MatrixXd::Zero(3, 52)))), ErrorCode::Format);
        MNE_COMPARE(changed("lcmv-lcmv.h5", set("whitener", H5ioValue::vector(Eigen::VectorXd::Zero(3)))), ErrorCode::Format);
        MNE_COMPARE(changed("lcmv-lcmv.h5", set("source_nn", H5ioValue::matrix(Eigen::MatrixXd::Zero(42, 2)))), ErrorCode::Format);
        MNE_COMPARE(changed("lcmv-lcmv.h5", set("max_power_ori", H5ioValue::array(HDF5Value::fromStrings({"a"}, {1})))), ErrorCode::Format);
        // The vertices of MNE-Python before 0.21 (one array), the other options
        const auto older = read_beamformer(mne::test::h5io_variant(kData / "lcmv-lcmv.h5", "mnepython", dir.file_path("older-lcmv.h5"), [](H5ioValue& state) {
            Eigen::VectorXd all(42);
            for (Eigen::Index i = 0; i < 42; ++i) {
                all[i] = static_cast<double>(i);
            }
            state.insert("vertices", H5ioValue::vector(all));
            state.insert("weight_norm", H5ioValue::string("nai"));
            state.insert("pick_ori", H5ioValue::string("normal"));
            state.insert("inversion", H5ioValue::string("single"));
        }));
        MNE_VERIFY(older && older->spaceSizes.size() == 1 && older->weightNorm == BeamformerWeightNorm::NAI && older->pickOri == BeamformerPickOri::Normal && older->inversion == BeamformerInversion::Single);
        const auto other = read_beamformer(mne::test::h5io_variant(kData / "lcmv-lcmv.h5", "mnepython", dir.file_path("other-lcmv.h5"), [](H5ioValue& state) {
            state.insert("weight_norm", H5ioValue::string("other"));
            state.insert("pick_ori", H5ioValue::string("other"));
        }));
        MNE_VERIFY(other && other->weightNorm == BeamformerWeightNorm::None && other->pickOri == BeamformerPickOri::None);
        MNE_VERIFY(write_beamformer(dir.file_path("nai-lcmv.h5"), *older).has_value());
        MNE_VERIFY(write_beamformer(dir.file_path("none-lcmv.h5"), *other).has_value());
        // The frequencies of a DICS filter as the bins of its CSD
        const auto binned = read_beamformer(mne::test::h5io_variant(kData / "dics-dics.h5", "mnepython", dir.file_path("binned-dics.h5"), [](H5ioValue& state) {
            H5ioValue csdState = *state.find("csd");
            H5ioValue bins = H5ioValue::list();
            H5ioValue bin = H5ioValue::list();
            bin.append(H5ioValue::real(10.0));
            bin.append(H5ioValue::real(12.0));
            bins.append(std::move(bin));
            csdState.insert("frequencies", bins);
            state.insert("csd", csdState);
        }));
        MNE_VERIFY(binned && binned->frequencies.size() == 1 && binned->frequencies[0] == 11.0);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

MNE_TEST_MAIN(TestInvBeamformerIOPython, MNE_TEST(readsAndAppliesMNEPythonFilters), MNE_TEST(writesFiltersMNEPythonReads), MNE_TEST(refusesOtherFiles))
