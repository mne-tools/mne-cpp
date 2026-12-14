//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_field_map.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Cross-validation test for FieldMap against MNE-Python reference.
 *
 * This test:
 *   1. Loads the evoked data, coil definitions, and head surface of the MNE
 *      sample dataset and computes field-mapping matrices via FieldMap.
 *   2. Compares them element-wise with MNE-Python reference values in
 *      mne-cpp-test-data/Result/parity/field_map, produced by
 *      make_field_map_fixtures.py, make_multi_evoked_fixtures.py and
 *      make_helmet_fixtures.py (mne 1.13.2) from the same sample data.
 *
 * The test covers both MEG (magnetometers + gradiometers) and EEG modalities,
 * validating self-dot products, surface-dot products, and the final SVD-based
 * mapping matrix.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/fwd/field_map.h>
#include <mne/base/string_utils.h>
#include <mne/io/io.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/transform.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fwd/bem/bem_surface_set.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <string>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <utility>
#include <optional>
#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// HELPER: Load a .npy file (double, float, or int64)
//=============================================================================================================

namespace
{

/**
 * Minimal .npy parser – supports float64 / float32 / int64, C-order, 1-D or 2-D.
 * Returns data as MatrixXd (or VectorXd for 1-D).
 */
MatrixXd loadNpy(const std::string& path)
{
    std::ifstream f(mne::path_from_utf8(path), std::ios::binary);
    if (!f) {
        Log::warning("loadNpy: Cannot open {}", path);
        return MatrixXd();
    }
    const std::string data{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    f.close();

    const char* d = data.data();
    // Magic: \x93NUMPY. 0x93 does not fit in a signed char, so compare the byte
    // as unsigned rather than casting a value that overflows (MSVC C4310).
    if (data.size() < 10 || static_cast<unsigned char>(d[0]) != 0x93u || d[1] != 'N') {
        Log::warning("loadNpy: Bad magic {}", path);
        return MatrixXd();
    }

    uint8_t major = static_cast<uint8_t>(d[6]);
    uint16_t headerLen = 0;
    int headerOffset = 0;
    if (major == 1) {
        headerLen = *reinterpret_cast<const uint16_t*>(d + 8);
        headerOffset = 10;
    } else { // version 2
        uint32_t hl = *reinterpret_cast<const uint32_t*>(d + 8);
        headerLen = static_cast<uint16_t>(hl);
        headerOffset = 12;
    }

    const std::string hdr(d + headerOffset, headerLen);

    // Parse dtype
    bool isFloat64 = hdr.contains("<f8") || hdr.contains("float64");
    bool isFloat32 = hdr.contains("<f4") || hdr.contains("float32");
    bool isInt64 = hdr.contains("<i8") || hdr.contains("int64");
    int elemSize = isFloat64 ? 8 : (isFloat32 ? 4 : (isInt64 ? 8 : 0));
    if (elemSize == 0) {
        Log::warning("loadNpy: Unsupported dtype in {} {}", path, hdr);
        return MatrixXd();
    }

    // Parse shape
    const std::size_t shapeStart = hdr.find('(');
    const std::size_t shapeEnd = hdr.find(')');
    std::string shapeStr(mne::trimmed(hdr.substr(shapeStart + 1, shapeEnd - shapeStart - 1)));
    // Remove trailing comma for 1-D: "(306,)"
    if (shapeStr.ends_with(','))
        shapeStr.pop_back();

    mne::StringList dims = mne::split(shapeStr, ',', true);
    int rows = 1, cols = 1;
    if (dims.size() == 1) {
        rows = mne::to_int(mne::trimmed(dims[0])).value_or(0);
        cols = 1;
    } else if (dims.size() == 2) {
        rows = mne::to_int(mne::trimmed(dims[0])).value_or(0);
        cols = mne::to_int(mne::trimmed(dims[1])).value_or(0);
    }

    const char* dataPtr = d + headerOffset + headerLen;
    int64_t dataSize = data.size() - headerOffset - headerLen;
    if (dataSize < static_cast<int64_t>(rows) * cols * elemSize) {
        Log::warning("loadNpy: Data too short {}", path);
        return MatrixXd();
    }

    MatrixXd result(rows, cols);
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            int idx = r * cols + c;
            if (isFloat64) {
                double val;
                memcpy(&val, dataPtr + idx * 8, 8);
                result(r, c) = val;
            } else if (isFloat32) {
                float val;
                memcpy(&val, dataPtr + idx * 4, 4);
                result(r, c) = static_cast<double>(val);
            } else if (isInt64) {
                int64_t val;
                memcpy(&val, dataPtr + idx * 8, 8);
                result(r, c) = static_cast<double>(val);
            }
        }
    }
    return result;
}

/**
 * Reads the non-empty lines of a text file, trimmed; nothing if the file cannot be read.
 */
std::optional<StringList> readLines(const std::string& path)
{
    std::ifstream f(mne::path_from_utf8(path));
    if (!f) {
        return std::nullopt;
    }
    StringList lines;
    std::string line;
    while (std::getline(f, line)) {
        const std::string_view text = mne::trimmed(line);
        if (!text.empty()) {
            lines.emplace_back(text);
        }
    }
    return lines;
}

//=============================================================================================================

/**
 * Compare two matrices element-wise with relative + absolute tolerance.
 * Returns the maximum relative error found.
 */
double compareMatrices(const MatrixXd& a, const MatrixXd& b,
                       double rtol, double atol,
                       const std::string& label,
                       int& nFail)
{
    if (a.rows() != b.rows() || a.cols() != b.cols()) {
        Log::warning("{} shape mismatch: {} x {} vs {} x {}", label, a.rows(), a.cols(), b.rows(), b.cols());
        nFail = -1;
        return 1e30;
    }

    nFail = 0;
    double maxRelErr = 0.0;
    for (int r = 0; r < a.rows(); ++r) {
        for (int c = 0; c < a.cols(); ++c) {
            double va = a(r, c);
            double vb = b(r, c);
            double diff = std::abs(va - vb);
            double denom = std::max(std::abs(va), std::abs(vb));
            double relErr = (denom > atol) ? (diff / denom) : 0.0;
            if (diff > atol && relErr > rtol) {
                ++nFail;
                if (nFail <= 5) {
                    Log::warning("  {} {}", label, std::format("({},{}): cpp={:.8e} py={:.8e} diff={:.4e} rel={:.4e}", r, c, va, vb, diff, relErr));
                }
            }
            maxRelErr = std::max(maxRelErr, relErr);
        }
    }
    return maxRelErr;
}

/**
 * Compute vertex normals from vertices and triangles.
 * (Simple area-weighted averaging per face.)
 */
[[maybe_unused]] MatrixX3f computeVertexNormals(const MatrixX3f& verts, const MatrixX3i& tris)
{
    MatrixX3f norms = MatrixX3f::Zero(verts.rows(), 3);
    for (int t = 0; t < tris.rows(); ++t) {
        int i0 = tris(t, 0), i1 = tris(t, 1), i2 = tris(t, 2);
        Vector3f e1 = verts.row(i1) - verts.row(i0);
        Vector3f e2 = verts.row(i2) - verts.row(i0);
        Vector3f fn = e1.cross(e2); // area-weighted normal
        norms.row(i0) += fn.transpose();
        norms.row(i1) += fn.transpose();
        norms.row(i2) += fn.transpose();
    }
    for (int i = 0; i < norms.rows(); ++i) {
        float len = norms.row(i).norm();
        if (len > 0.0f)
            norms.row(i) /= len;
    }
    return norms;
}

} // anonymous namespace

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestFieldMap
{
public:
    TestFieldMap();

public:
    void initTestCase();
    void testMegMapping();
    void testEegMapping();
    void testMappingProjectorVariants();
    void testEegMappingApplySymmetry();
    void testMultiEvokedMegMapping();
    void testMultiEvokedEegMapping();
    void testHelmetFieldMap();
    void cleanupTestCase();

private:
    // ── Paths ─────────────────────────────────────────────────────────
    std::string m_dataDir;     // MNE sample data root
    std::string m_refDir;      // MNE-Python reference values for one evoked set
    std::string m_coilDefPath; // coil_def.dat

    // ── Data ──────────────────────────────────────────────────────────
    EvokedSet m_evokedSet;
    Evoked m_evoked;

    // Head surface (in head coordinates)
    MatrixX3f m_surfVerts;
    MatrixX3f m_surfNorms;

    // Sphere origin
    Vector3f m_origin;

    // Coil sets
    std::unique_ptr<SensorCoilSet> m_megCoils;
    std::unique_ptr<SensorCoilSet> m_eegCoils;

    // C++ computed mapping matrices
    std::unique_ptr<MatrixXf> m_megMapping;
    std::unique_ptr<MatrixXf> m_eegMapping;

    // Python reference matrices
    MatrixXd m_refMegMapping;
    MatrixXd m_refEegMapping;

    bool m_hasMeg = false;
    bool m_hasEeg = false;
    bool m_multiEvokedOk = false;

    // ── Multi-evoked cross-validation ─────────────────────────────────
    std::string m_multiRefDir;
    int m_numConditions = 0;
    mne::StringList m_conditionNames;
    std::vector<int> m_peakTimes;
    mne::StringList m_megChNames;
    mne::StringList m_eegChNames;
};

//=============================================================================================================
// IMPLEMENTATION
//=============================================================================================================

TestFieldMap::TestFieldMap()
{
}

//=============================================================================================================

void TestFieldMap::initTestCase()
{
    // ── Locate data ────────────────────────────────────────────────────
    // Try several data locations (MNE_DATA env var, home dir, app-relative)
    mne::StringList dataDirs;
    const char* envMneData = std::getenv("MNE_DATA"); // NOLINT(concurrency-mt-unsafe): read-only, no setenv here
    if (envMneData != nullptr && *envMneData != '\0') {
        dataDirs.push_back(std::string(envMneData) + "/MNE-sample-data");
    }
    if (const char* home = std::getenv("HOME"); home != nullptr) { // NOLINT(concurrency-mt-unsafe): read-only
        dataDirs.push_back(std::string(home) + "/mne_data/MNE-sample-data");
    }
    dataDirs.push_back(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data");
    for (const auto& dd : dataDirs) {
        if (std::filesystem::exists(mne::path_from_utf8(dd + "/MEG/sample/sample_audvis-ave.fif"))) {
            m_dataDir = dd;
            break;
        }
    }
    MNE_VERIFY2(!m_dataDir.empty(),
                "Sample data not found. Set MNE_SAMPLE_DATA_DIR or place data in ~/mne_data/MNE-sample-data");

    std::string evokedPath = m_dataDir + "/MEG/sample/sample_audvis-ave.fif";
    std::string transPath = m_dataDir + "/MEG/sample/sample_audvis_raw-trans.fif";
    std::string surfPath = m_dataDir + "/subjects/sample/bem/sample-head.fif";

    // Check that required data files exist
    if (!std::filesystem::exists(mne::path_from_utf8(transPath)))
        MNE_SKIP(("Transform file not found: " + transPath));
    if (!std::filesystem::exists(mne::path_from_utf8(surfPath)))
        MNE_SKIP(("Head surface file not found: " + surfPath));

    // Coil definitions
    m_coilDefPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/general/coilDefinitions/coil_def.dat";
    if (!std::filesystem::exists(mne::path_from_utf8(m_coilDefPath))) {
        // Try relative to source tree
        m_coilDefPath = mne::utf8_from_path(std::filesystem::absolute(std::filesystem::path(__FILE__)).parent_path()) +
            "/../../resources/general/coilDefinitions/coil_def.dat";
    }
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(m_coilDefPath)),
                ("coil_def.dat not found at: " + m_coilDefPath));

    Log::debug("Data dir:     {}", m_dataDir);
    Log::debug("Coil defs:    {}", m_coilDefPath);

    const std::string parityDir = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/parity/field_map";
    m_refDir = parityDir + "/single";
    m_multiRefDir = parityDir + "/multi";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(m_refDir + "/meg_mapping.npy")),
                ("MNE-Python field-map references missing in " + m_refDir));

    // ── Load sphere origin ─────────────────────────────────────────────
    MatrixXd originMat = loadNpy(m_refDir + "/origin.npy");
    MNE_COMPARE(originMat.rows(), 3);
    m_origin = originMat.col(0).cast<float>();
    Log::debug("Sphere origin: {} {} {}", m_origin(0), m_origin(1), m_origin(2));

    // ── Load surface vertices/normals from Python reference ────────────
    // (These are in head coordinates, matching what Python used.)
    MatrixXd refVerts = loadNpy(m_refDir + "/surface_verts.npy");
    MatrixXd refNorms = loadNpy(m_refDir + "/surface_norms.npy");
    MNE_VERIFY(refVerts.rows() > 0);
    MNE_VERIFY(refNorms.rows() == refVerts.rows());
    m_surfVerts = refVerts.cast<float>();
    m_surfNorms = refNorms.cast<float>();
    Log::debug("FreeSurferSurface: {} vertices", m_surfVerts.rows());

    // ── Load evoked data ───────────────────────────────────────────────
    {
        m_evokedSet = read_evokeds(evokedPath).value();
    }
    MNE_VERIFY(m_evokedSet.evoked.size() > 0);
    m_evoked = m_evokedSet.evoked[0];
    Log::debug("Evoked: {} channels: {}", m_evoked.comment, m_evoked.info.chs.size());

    // ── Build coil sets ────────────────────────────────────────────────
    auto templates =
        SensorCoilSet::read_coil_defs(m_coilDefPath);
    MNE_VERIFY(templates != nullptr);

    // Classify channels (matching Python's pick_types)
    std::vector<ChannelInfo> megChs, eegChs;
    StringList megChNames, eegChNames;
    for (int k = 0; k < std::ssize(m_evoked.info.chs); ++k) {
        const auto& ch = m_evoked.info.chs[k];
        if (std::ranges::contains(m_evoked.info.bads, ch.ch_name))
            continue;
        if (ch.kind == FIFFV_MEG_CH) {
            megChs.push_back(ch);
            megChNames.push_back(ch.ch_name);
        } else if (ch.kind == FIFFV_EEG_CH) {
            eegChs.push_back(ch);
            eegChNames.push_back(ch.ch_name);
        }
    }
    Log::debug("Good MEG channels: {} Good EEG channels: {}", megChs.size(), eegChs.size());

    // MEG coils (in head coords – no device→head transform for coil creation
    // since MNE-Python _create_meg_coils with acc='normal' uses no transform)
    if (megChs.size() > 0) {
        m_megCoils = templates->create_meg_coils(
            megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL, mne::Transform());
        m_hasMeg = (m_megCoils && m_megCoils->ncoil() > 0);
        Log::debug("MEG coil set: {} coils", (m_hasMeg ? m_megCoils->ncoil() : 0));
    }

    // EEG electrodes (in head coords)
    if (eegChs.size() > 0) {
        m_eegCoils = SensorCoilSet::create_eeg_els(
            eegChs, static_cast<int>(eegChs.size()), mne::Transform());
        m_hasEeg = (m_eegCoils && m_eegCoils->ncoil() > 0);
        Log::debug("EEG electrode set: {} electrodes", (m_hasEeg ? m_eegCoils->ncoil() : 0));
    }

    // ── Compute C++ field maps (WITH SSP projection) ──────────────────
    if (m_hasMeg) {
        Log::debug("Computing MEG mapping (C++ with SSP)...");
        m_megMapping = FieldMap::computeMegMapping(
            *m_megCoils, m_surfVerts, m_surfNorms, m_origin,
            m_evoked.info, megChNames,
            0.06f, 1e-4f);
        MNE_VERIFY(m_megMapping != nullptr);
        Log::debug("MEG mapping: {} x {}", m_megMapping->rows(), m_megMapping->cols());
    }

    if (m_hasEeg) {
        Log::debug("Computing EEG mapping (C++ with SSP + avg ref)...");
        m_eegMapping = FieldMap::computeEegMapping(
            *m_eegCoils, m_surfVerts, m_origin,
            m_evoked.info, eegChNames,
            0.06f, 1e-3f);
        MNE_VERIFY(m_eegMapping != nullptr);
        Log::debug("EEG mapping: {} x {}", m_eegMapping->rows(), m_eegMapping->cols());
    }

    // ── Load Python reference matrices ─────────────────────────────────
    if (m_hasMeg) {
        m_refMegMapping = loadNpy(m_refDir + "/meg_mapping.npy");
        MNE_VERIFY(m_refMegMapping.rows() > 0);
    }

    if (m_hasEeg) {
        m_refEegMapping = loadNpy(m_refDir + "/eeg_mapping.npy");
        MNE_VERIFY(m_refEegMapping.rows() > 0);
    }

    Log::debug("=== initTestCase complete ===");
}

//=============================================================================================================

void TestFieldMap::testMegMapping()
{
    if (!m_hasMeg)
        MNE_SKIP("No MEG data available");

    MNE_VERIFY(m_megMapping != nullptr);
    MNE_VERIFY(m_refMegMapping.rows() > 0);

    Log::debug("MEG mapping C++ shape: {} x {}", m_megMapping->rows(), m_megMapping->cols());
    Log::debug("MEG mapping Py  shape: {} x {}", m_refMegMapping.rows(), m_refMegMapping.cols());

    // The Python reference may have different row/col ordering depending
    // on how _do_surface_dots returns data. Let's handle both cases.
    MatrixXd cppMapping = m_megMapping->cast<double>();
    MatrixXd pyMapping = m_refMegMapping;

    // If Python has transposed shape, transpose our reference
    if (pyMapping.rows() == cppMapping.cols() && pyMapping.cols() == cppMapping.rows()) {
        Log::debug("Transposing Python reference to match C++ shape");
        pyMapping.transposeInPlace();
    }

    MNE_COMPARE(static_cast<int>(cppMapping.rows()), static_cast<int>(pyMapping.rows()));
    MNE_COMPARE(static_cast<int>(cppMapping.cols()), static_cast<int>(pyMapping.cols()));

    // Compare with tolerance
    // The "accurate" mode with 100 Legendre terms should agree very closely.
    // MNE-Python uses a LUT with 20000 interpolation points whereas mne-cpp
    // evaluates the Legendre series directly, so small differences are expected.
    const double rtol = 0.05;  // 5% relative tolerance
    const double atol = 1e-20; // absolute tolerance for near-zero values
    int nFail = 0;
    double maxRelErr = compareMatrices(cppMapping, pyMapping, rtol, atol,
                                       "MEG_mapping", nFail);

    Log::debug("MEG mapping: max relative error = {} failures = {} of {} elements", maxRelErr, nFail, cppMapping.rows() * cppMapping.cols());

    // Allow up to 1% of elements to exceed the tolerance
    // (edge effects for vertices very close to sensors)
    double failRate = static_cast<double>(nFail) / (cppMapping.rows() * cppMapping.cols());
    MNE_VERIFY2(failRate < 0.01,
                std::format("MEG mapping: {:.2f}% elements exceed tolerance (max rel err = {:.4e})", failRate * 100.0, maxRelErr));

    Log::debug("MEG mapping cross-validation PASSED (max rel err: {} )", maxRelErr);
}

//=============================================================================================================

void TestFieldMap::testEegMapping()
{
    if (!m_hasEeg)
        MNE_SKIP("No EEG data available");

    MNE_VERIFY(m_eegMapping != nullptr);
    MNE_VERIFY(m_refEegMapping.rows() > 0);

    Log::debug("EEG mapping C++ shape: {} x {}", m_eegMapping->rows(), m_eegMapping->cols());
    Log::debug("EEG mapping Py  shape: {} x {}", m_refEegMapping.rows(), m_refEegMapping.cols());

    MatrixXd cppMapping = m_eegMapping->cast<double>();
    MatrixXd pyMapping = m_refEegMapping;

    if (pyMapping.rows() == cppMapping.cols() && pyMapping.cols() == cppMapping.rows()) {
        Log::debug("Transposing Python reference to match C++ shape");
        pyMapping.transposeInPlace();
    }

    MNE_COMPARE(static_cast<int>(cppMapping.rows()), static_cast<int>(pyMapping.rows()));
    MNE_COMPARE(static_cast<int>(cppMapping.cols()), static_cast<int>(pyMapping.cols()));

    const double rtol = 0.05;
    const double atol = 1e-20;
    int nFail = 0;
    double maxRelErr = compareMatrices(cppMapping, pyMapping, rtol, atol,
                                       "EEG_mapping", nFail);

    Log::debug("EEG mapping: max relative error = {} failures = {} of {} elements", maxRelErr, nFail, cppMapping.rows() * cppMapping.cols());

    double failRate = static_cast<double>(nFail) / (cppMapping.rows() * cppMapping.cols());
    MNE_VERIFY2(failRate < 0.01,
                std::format("EEG mapping: {:.2f}% elements exceed tolerance (max rel err = {:.4e})", failRate * 100.0, maxRelErr));

    Log::debug("EEG mapping cross-validation PASSED (max rel err: {} )", maxRelErr);
}

//=============================================================================================================

void TestFieldMap::testMappingProjectorVariants()
{
    if (!m_hasMeg || !m_hasEeg)
        MNE_SKIP("Needs MEG and EEG data");

    StringList eegNames;
    for (const ChannelInfo& ch : m_evoked.info.chs) {
        if (ch.kind == FIFFV_EEG_CH && !std::ranges::contains(m_evoked.info.bads, ch.ch_name))
            eegNames.push_back(ch.ch_name);
    }

    // Same thresholds as testMegMapping/testEegMapping: 5% per element, at most 1% outliers.
    auto check = [](const std::unique_ptr<MatrixXf>& got, const MatrixXd& ref, const MatrixXd& other, const std::string& label) {
        MNE_VERIFY(got != nullptr);
        int nFail = 0;
        compareMatrices(got->cast<double>(), ref, 0.05, 1e-20, label, nFail);
        MNE_VERIFY2(nFail >= 0 && nFail < 0.01 * ref.size(), std::format("{}: {} elements differ", label, nFail));
        // The variant must differ from the default map, or the comparison proves nothing.
        MNE_VERIFY2((ref - other).norm() > 0.1 * other.norm(), (label + " reference equals the default map"));
    };

    // Overloads without Info apply neither SSP nor the average reference.
    check(FieldMap::computeMegMapping(*m_megCoils, m_surfVerts, m_surfNorms, m_origin, 0.06f, 1e-4f),
          loadNpy(m_refDir + "/meg_mapping_noproj.npy"), m_refMegMapping, "MEG without projectors");
    check(FieldMap::computeEegMapping(*m_eegCoils, m_surfVerts, m_origin, 0.06f, 1e-3f),
          loadNpy(m_refDir + "/eeg_mapping_noproj.npy"), m_refEegMapping, "EEG without projectors");

    // Without the average-reference projector the map keeps its mean over vertices.
    Info info = m_evoked.info;
    info.projs.erase(std::remove_if(info.projs.begin(), info.projs.end(),
                                    [](const Projection& p) { return p.kind == FIFFV_PROJ_ITEM_EEG_AVREF; }),
                     info.projs.end());
    MNE_COMPARE(info.projs.size(), m_evoked.info.projs.size() - 1);
    check(FieldMap::computeEegMapping(*m_eegCoils, m_surfVerts, m_origin, info, eegNames, 0.06f, 1e-3f),
          loadNpy(m_refDir + "/eeg_mapping_noavgref.npy"), m_refEegMapping, "EEG without average reference");

    // mne-python also recognises an average reference by its description alone.
    info = m_evoked.info;
    for (Projection& p : info.projs) {
        if (p.kind == FIFFV_PROJ_ITEM_EEG_AVREF)
            p.kind = FIFFV_PROJ_ITEM_FIELD;
    }
    auto byDesc = FieldMap::computeEegMapping(*m_eegCoils, m_surfVerts, m_origin, info, eegNames, 0.06f, 1e-3f);
    MNE_VERIFY(byDesc != nullptr);
    MNE_VERIFY((byDesc->colwise().sum().cwiseAbs().maxCoeff()) <= 1e-4f * byDesc->cwiseAbs().sum() / byDesc->cols());
    MNE_VERIFY(((*byDesc) - (*m_eegMapping)).norm() <= 1e-6f * m_eegMapping->norm());

    // Invalid input.
    MNE_VERIFY(!FieldMap::computeMegMapping(*m_megCoils, m_surfVerts, m_surfNorms.topRows(1), m_origin, 0.06f, 1e-4f));
    MNE_VERIFY(!FieldMap::computeMegMapping(*m_megCoils, MatrixX3f(), MatrixX3f(), m_origin, m_evoked.info, {}, 0.06f, 1e-4f));
    MNE_VERIFY(!FieldMap::computeEegMapping(*m_eegCoils, MatrixX3f(), m_origin, 0.06f, 1e-3f));
    MNE_VERIFY(!FieldMap::computeEegMapping(*m_eegCoils, MatrixX3f(), m_origin, m_evoked.info, eegNames, 0.06f, 1e-3f));
}

//=============================================================================================================

void TestFieldMap::testEegMappingApplySymmetry()
{
    if (!m_hasEeg)
        MNE_SKIP("No EEG data available");
    MNE_VERIFY(m_eegMapping != nullptr);

    // The EEG map is average referenced: a potential common to all electrodes maps to no field
    const VectorXf common = (*m_eegMapping) * VectorXf::Ones(m_eegMapping->cols());
    VectorXf single = VectorXf::Zero(m_eegMapping->cols());
    single(0) = 1.0f;
    const float scale = ((*m_eegMapping) * single).cwiseAbs().maxCoeff();
    MNE_VERIFY(scale > 0.0f);
    MNE_VERIFY2(common.cwiseAbs().maxCoeff() < 1e-4f * scale,
                std::format("{} vs {}", common.cwiseAbs().maxCoeff(), scale));
}

//=============================================================================================================

void TestFieldMap::testMultiEvokedMegMapping()
{
    if (!m_hasMeg)
        MNE_SKIP("No MEG data available");
    MNE_VERIFY(m_megMapping != nullptr);

    if (!m_multiEvokedOk) {
        // Load condition metadata
        {
            const std::optional<StringList> lines = readLines(m_multiRefDir + "/conditions.txt");
            MNE_VERIFY(lines.has_value());
            for (const std::string& line : *lines)
                m_conditionNames.push_back(line);
        }
        m_numConditions = static_cast<int>(m_conditionNames.size());
        MNE_VERIFY2(m_numConditions > 0, "No conditions found in reference");
        Log::debug("Conditions: {} {}", m_numConditions, mne::join(m_conditionNames, ", "));

        {
            const std::optional<StringList> lines = readLines(m_multiRefDir + "/peak_times.txt");
            MNE_VERIFY(lines.has_value());
            for (const std::string& line : *lines)
                m_peakTimes.push_back(mne::to_int(line).value_or(0));
        }

        // Load MEG channel names used by Python
        {
            if (const std::optional<StringList> lines = readLines(m_multiRefDir + "/meg_ch_names.txt")) {
                m_megChNames = *lines;
            }
        }

        // Load EEG channel names used by Python
        {
            if (const std::optional<StringList> lines = readLines(m_multiRefDir + "/eeg_ch_names.txt")) {
                m_eegChNames = *lines;
            }
        }

        m_multiEvokedOk = true;
    }
    MNE_VERIFY(m_multiEvokedOk);

    // ── Compare MEG mapped fields for each condition ───────────────────
    Log::debug("\n=== Multi-Evoked MEG Cross-Validation ===");

    for (int ci = 0; ci < m_numConditions; ++ci) {
        Log::debug("\n--- Condition {} : {} ---", ci, m_conditionNames[ci]);

        // Load Python references
        MatrixXd pyMegMapping = loadNpy(m_multiRefDir + "/meg_mapping.npy");
        VectorXd pyMegDataPeak = loadNpy(m_multiRefDir + std::format("/meg_data_cond{}.npy", ci)).col(0);
        VectorXd pyMegMappedPeak = loadNpy(m_multiRefDir + std::format("/meg_mapped_cond{}.npy", ci)).col(0);
        MatrixXd pyMegDataAll = loadNpy(m_multiRefDir + std::format("/meg_data_cond{}_all.npy", ci));
        MatrixXd pyMegMappedAll = loadNpy(m_multiRefDir + std::format("/meg_mapped_cond{}_all.npy", ci));

        MNE_VERIFY2(pyMegDataPeak.size() > 0,
                    std::format("Failed to load MEG data for condition {}", ci));
        MNE_VERIFY2(pyMegMappedPeak.size() > 0,
                    std::format("Failed to load MEG mapped for condition {}", ci));

        Log::debug("  Python MEG data: {} x {}", pyMegDataAll.rows(), pyMegDataAll.cols());
        Log::debug("  Python MEG mapped: {} x {}", pyMegMappedAll.rows(), pyMegMappedAll.cols());

        // Get the evoked data for this condition
        MNE_VERIFY2(ci < std::ssize(m_evokedSet.evoked),
                    std::format("Condition {} out of range ({} available)", ci, m_evokedSet.evoked.size()));
        const Evoked& evoked = m_evokedSet.evoked[ci];
        Log::debug("  C++ evoked: {} channels: {} times: {}", evoked.comment, evoked.info.chs.size(), evoked.data.cols());

        // Build channel pick indices matching Python's channel order
        std::vector<int> megPick;
        for (const std::string& chName : m_megChNames) {
            const int idx = mne::index_of(evoked.info.ch_names, mne::trimmed(chName));
            MNE_VERIFY2(idx >= 0,
                        std::format("MEG channel '{}' not found in evoked {}", chName, ci));
            megPick.push_back(idx);
        }

        Log::debug("  MEG picks: {} channels", megPick.size());
        MNE_COMPARE(megPick.size(), m_megMapping->cols());

        // Compare at peak time point
        int peakIdx = m_peakTimes[ci];
        Log::debug("  Peak time index: {}", peakIdx);

        // Extract C++ channel data at peak
        VectorXf cppMeasPeak(megPick.size());
        for (int i = 0; i < static_cast<int>(megPick.size()); ++i)
            cppMeasPeak(i) = static_cast<float>(evoked.data(megPick[i], peakIdx));

        // Apply C++ mapping
        VectorXf cppMappedPeak = (*m_megMapping) * cppMeasPeak;

        // Compare channel data first (allow small differences from SSP application)
        Log::debug("  Comparing MEG channel data at peak...");
        {
            int nFail = 0;
            double maxRelErr = 0.0;
            for (int i = 0; i < static_cast<int>(megPick.size()); ++i) {
                double va = cppMeasPeak(i);
                double vb = pyMegDataPeak(i);
                double diff = std::abs(va - vb);
                double denom = std::max(std::abs(va), std::abs(vb));
                double relErr = (denom > 1e-30) ? (diff / denom) : 0.0;
                if (diff > 1e-30 && relErr > 2e-3) {
                    ++nFail;
                    if (nFail <= 3)
                        Log::warning("    data mismatch ch {} : {} vs {} rel= {}", i, va, vb, relErr);
                }
                maxRelErr = std::max(maxRelErr, relErr);
            }
            Log::debug("  MEG data: maxRelErr= {} failures= {}", maxRelErr, nFail);
            MNE_VERIFY2(nFail == 0,
                        std::format("Cond {}: MEG channel data mismatch at peak ({} failures, maxRelErr={})", ci, nFail, maxRelErr));
        }

        // Compare mapped field values at peak
        Log::debug("  Comparing MEG mapped field at peak...");
        {
            int nFail = 0;
            double maxRelErr = compareMatrices(
                cppMappedPeak.cast<double>(),
                pyMegMappedPeak,
                0.05, 1e-20, std::format("MEG_mapped_cond{}_peak", ci), nFail);

            double failRate = static_cast<double>(nFail) / cppMappedPeak.size();
            Log::debug("  MEG mapped peak: maxRelErr= {} failures= {} of {} {}", maxRelErr, nFail, cppMappedPeak.size(), std::format("({:.3f}%)", failRate * 100.0));
            Log::debug("  C++ range: [ {} , {} ]", cppMappedPeak.minCoeff(), cppMappedPeak.maxCoeff());
            Log::debug("  Py  range: [ {} , {} ]", pyMegMappedPeak.minCoeff(), pyMegMappedPeak.maxCoeff());

            MNE_VERIFY2(failRate < 0.01,
                        std::format("Cond {}: MEG mapped peak {:.2f}% elements exceed 5% tolerance", ci, failRate * 100.0));
        }

        // Compare mapped fields across ALL time points
        Log::debug("  Comparing MEG mapped field across all time points...");
        {
            int totalFail = 0;
            int totalElements = 0;
            double globalMaxRelErr = 0.0;

            int nTimes = std::min(static_cast<int>(evoked.data.cols()),
                                  static_cast<int>(pyMegMappedAll.cols()));

            for (int t = 0; t < nTimes; ++t) {
                // Extract C++ data at time t
                VectorXf cppMeas(megPick.size());
                for (int i = 0; i < static_cast<int>(megPick.size()); ++i)
                    cppMeas(i) = static_cast<float>(evoked.data(megPick[i], t));

                VectorXf cppMapped = (*m_megMapping) * cppMeas;
                VectorXd pyMapped = pyMegMappedAll.col(t);

                int nFail = 0;
                double maxRelErr = compareMatrices(
                    cppMapped.cast<double>(),
                    pyMapped,
                    0.05, 1e-20,
                    std::format("MEG_cond{}_t{}", ci, t), nFail);

                totalFail += nFail;
                totalElements += cppMapped.size();
                globalMaxRelErr = std::max(globalMaxRelErr, maxRelErr);
            }

            double totalFailRate = static_cast<double>(totalFail) / totalElements;
            Log::debug("  MEG all times: maxRelErr= {} totalFail= {} of {} {}", globalMaxRelErr, totalFail, totalElements, std::format("({:.4f}%)", totalFailRate * 100.0));

            MNE_VERIFY2(totalFailRate < 0.01,
                        std::format("Cond {}: MEG all-times {:.2f}% elements exceed 5% tolerance", ci, totalFailRate * 100.0));
        }
    }

    Log::debug("\n=== Multi-Evoked MEG Cross-Validation PASSED ===");
}

//=============================================================================================================

void TestFieldMap::testMultiEvokedEegMapping()
{
    if (!m_hasEeg)
        MNE_SKIP("No EEG data available");
    MNE_VERIFY(m_eegMapping != nullptr);
    MNE_VERIFY(m_multiEvokedOk);

    Log::debug("\n=== Multi-Evoked EEG Cross-Validation ===");

    for (int ci = 0; ci < m_numConditions; ++ci) {
        Log::debug("\n--- Condition {} : {} ---", ci, m_conditionNames[ci]);

        // Load Python references
        VectorXd pyEegDataPeak = loadNpy(m_multiRefDir + std::format("/eeg_data_cond{}.npy", ci)).col(0);
        VectorXd pyEegMappedPeak = loadNpy(m_multiRefDir + std::format("/eeg_mapped_cond{}.npy", ci)).col(0);
        MatrixXd pyEegMappedAll = loadNpy(m_multiRefDir + std::format("/eeg_mapped_cond{}_all.npy", ci));

        MNE_VERIFY2(pyEegDataPeak.size() > 0,
                    std::format("Failed to load EEG data for condition {}", ci));

        const Evoked& evoked = m_evokedSet.evoked[ci];

        // Build EEG channel pick indices
        std::vector<int> eegPick;
        for (const std::string& chName : m_eegChNames) {
            const int idx = mne::index_of(evoked.info.ch_names, mne::trimmed(chName));
            MNE_VERIFY2(idx >= 0,
                        std::format("EEG channel '{}' not found in evoked {}", chName, ci));
            eegPick.push_back(idx);
        }

        MNE_COMPARE(eegPick.size(), m_eegMapping->cols());

        // Compare at peak time point
        int peakIdx = m_peakTimes[ci];

        VectorXf cppMeasPeak(eegPick.size());
        for (int i = 0; i < static_cast<int>(eegPick.size()); ++i)
            cppMeasPeak(i) = static_cast<float>(evoked.data(eegPick[i], peakIdx));

        VectorXf cppMappedPeak = (*m_eegMapping) * cppMeasPeak;

        // Compare channel data (allow small differences from SSP / float precision)
        {
            int nFail = 0;
            for (int i = 0; i < static_cast<int>(eegPick.size()); ++i) {
                double diff = std::abs(cppMeasPeak(i) - pyEegDataPeak(i));
                double denom = std::max(std::abs((double)cppMeasPeak(i)), std::abs(pyEegDataPeak(i)));
                if (diff > 1e-30 && denom > 1e-30 && (diff / denom) > 2e-3)
                    ++nFail;
            }
            MNE_VERIFY2(nFail == 0,
                        std::format("Cond {}: EEG channel data mismatch ({} failures)", ci, nFail));
        }

        // Compare mapped at peak
        {
            int nFail = 0;
            double maxRelErr = compareMatrices(
                cppMappedPeak.cast<double>(),
                pyEegMappedPeak,
                0.05, 1e-20, std::format("EEG_mapped_cond{}_peak", ci), nFail);

            double failRate = static_cast<double>(nFail) / cppMappedPeak.size();
            Log::debug("  EEG mapped peak: maxRelErr= {} failures= {} of {} {}", maxRelErr, nFail, cppMappedPeak.size(), std::format("({:.3f}%)", failRate * 100.0));
            Log::debug("  C++ range: [ {} , {} ]", cppMappedPeak.minCoeff(), cppMappedPeak.maxCoeff());
            Log::debug("  Py  range: [ {} , {} ]", pyEegMappedPeak.minCoeff(), pyEegMappedPeak.maxCoeff());

            MNE_VERIFY2(failRate < 0.01,
                        std::format("Cond {}: EEG mapped peak {:.2f}% exceed tolerance", ci, failRate * 100.0));
        }

        // Compare across all time points
        {
            int totalFail = 0;
            int totalElements = 0;
            double globalMaxRelErr = 0.0;

            int nTimes = std::min(static_cast<int>(evoked.data.cols()),
                                  static_cast<int>(pyEegMappedAll.cols()));

            for (int t = 0; t < nTimes; ++t) {
                VectorXf cppMeas(eegPick.size());
                for (int i = 0; i < static_cast<int>(eegPick.size()); ++i)
                    cppMeas(i) = static_cast<float>(evoked.data(eegPick[i], t));

                VectorXf cppMapped = (*m_eegMapping) * cppMeas;
                VectorXd pyMapped = pyEegMappedAll.col(t);

                int nFail = 0;
                double maxRelErr = compareMatrices(
                    cppMapped.cast<double>(),
                    pyMapped,
                    0.05, 1e-20,
                    std::format("EEG_cond{}_t{}", ci, t), nFail);

                totalFail += nFail;
                totalElements += cppMapped.size();
                globalMaxRelErr = std::max(globalMaxRelErr, maxRelErr);
            }

            double totalFailRate = static_cast<double>(totalFail) / totalElements;
            Log::debug("  EEG all times: maxRelErr= {} totalFail= {} of {} {}", globalMaxRelErr, totalFail, totalElements, std::format("({:.4f}%)", totalFailRate * 100.0));

            MNE_VERIFY2(totalFailRate < 0.01,
                        std::format("Cond {}: EEG all-times {:.2f}% exceed tolerance", ci, totalFailRate * 100.0));
        }
    }

    Log::debug("\n=== Multi-Evoked EEG Cross-Validation PASSED ===");
}

//=============================================================================================================

void TestFieldMap::testHelmetFieldMap()
{
    // This test replicates the MNE-Python helmet example:
    // https://mne.tools/stable/auto_examples/visualization/mne_helmet.html
    //
    // It uses mne.make_field_map(evoked, ch_type="meg", origin="auto",
    //                            upsampling=2, subject="sample")
    // which maps MEG data onto the upsampled helmet surface with an
    // auto-fitted sphere origin.
    //
    // We compute the same mapping in C++ using FieldMap and compare.

    MNE_VERIFY(m_hasMeg);

    const std::string helmetRefDir = mne::utf8_from_path(mne::path_from_utf8(m_refDir).parent_path()) + "/helmet";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(helmetRefDir + "/meg_mapping.npy")),
                ("MNE-Python helmet references missing in " + helmetRefDir));

    // ── Load Python reference data ─────────────────────────────────────
    MatrixXd pyOriginMat = loadNpy(helmetRefDir + "/origin.npy");
    MNE_COMPARE(pyOriginMat.rows(), 3);
    Vector3f helmetOrigin = pyOriginMat.col(0).cast<float>();
    Log::debug("Helmet origin: {} {} {}", helmetOrigin(0), helmetOrigin(1), helmetOrigin(2));

    MatrixXd pyVerts = loadNpy(helmetRefDir + "/helmet_verts.npy");
    MatrixXd pyNorms = loadNpy(helmetRefDir + "/helmet_norms.npy");
    MNE_VERIFY(pyVerts.rows() > 0);
    MNE_COMPARE(pyNorms.rows(), pyVerts.rows());
    MatrixX3f helmetVerts = pyVerts.cast<float>();
    MatrixX3f helmetNorms = pyNorms.cast<float>();
    Log::debug("Helmet surface: {} vertices", helmetVerts.rows());

    MatrixXd pyMapping = loadNpy(helmetRefDir + "/meg_mapping.npy");
    MNE_VERIFY(pyMapping.rows() > 0);
    Log::debug("Python mapping: {} x {}", pyMapping.rows(), pyMapping.cols());

    // Load channel names
    mne::StringList helmetChNames;
    {
        const std::optional<StringList> lines = readLines(helmetRefDir + "/meg_ch_names.txt");
        MNE_VERIFY(lines.has_value());
        for (const std::string& line : *lines)
            helmetChNames.push_back(line);
    }
    Log::debug("Channels: {}", helmetChNames.size());

    // Load time index
    MatrixXd pyTimeIdx = loadNpy(helmetRefDir + "/time_index.npy");
    int timeIdx = static_cast<int>(pyTimeIdx(0, 0));
    Log::debug("Time index for t=0.083: {}", timeIdx);

    // Load reference mapped values at t=0.083
    VectorXd pyMappedT083 = loadNpy(helmetRefDir + "/meg_mapped_t083.npy").col(0);
    VectorXd pyDataT083 = loadNpy(helmetRefDir + "/meg_data_t083.npy").col(0);
    MatrixXd pyMappedAll = loadNpy(helmetRefDir + "/meg_mapped_all.npy");
    MNE_VERIFY(pyMappedT083.size() > 0);
    MNE_VERIFY(pyDataT083.size() > 0);

    // ── Compute C++ mapping with helmet surface + auto origin ──────────
    // Build MEG channel names matching C++ ordering
    std::vector<ChannelInfo> megChs;
    StringList cppMegChNames;
    for (int k = 0; k < std::ssize(m_evoked.info.chs); ++k) {
        const auto& ch = m_evoked.info.chs[k];
        if (std::ranges::contains(m_evoked.info.bads, ch.ch_name))
            continue;
        if (ch.kind == FIFFV_MEG_CH) {
            megChs.push_back(ch);
            cppMegChNames.push_back(ch.ch_name);
        }
    }

    // Create MEG coils in head coordinates (matching _make_surface_mapping)
    // The Python reference now creates coils in head coords using dev_head_t,
    // so the C++ side must do the same.
    auto templates =
        SensorCoilSet::read_coil_defs(m_coilDefPath);
    MNE_VERIFY(templates != nullptr);

    auto helmetCoils =
        templates->create_meg_coils(
            megChs, static_cast<int>(megChs.size()), FWD_COIL_ACCURACY_NORMAL, m_evoked.info.dev_head_t);
    MNE_VERIFY(helmetCoils && helmetCoils->ncoil() > 0);
    Log::debug("C++ MEG coils: {} (in head coordinates)", helmetCoils->ncoil());

    Log::debug("Computing C++ MEG mapping on helmet (with SSP)...");
    std::unique_ptr<MatrixXf> cppMapping = FieldMap::computeMegMapping(
        *helmetCoils, helmetVerts, helmetNorms, helmetOrigin,
        m_evoked.info, cppMegChNames,
        0.06f, 1e-4f);
    MNE_VERIFY(cppMapping != nullptr);
    Log::debug("C++ mapping: {} x {}", cppMapping->rows(), cppMapping->cols());

    // ── Compare mapping matrices ───────────────────────────────────────
    Log::debug("\n=== Helmet Mapping Matrix Comparison ===");
    {
        MatrixXd cppMap = cppMapping->cast<double>();

        // Handle possible transpose
        if (pyMapping.rows() == cppMap.cols() && pyMapping.cols() == cppMap.rows()) {
            Log::debug("Transposing Python reference");
            pyMapping.transposeInPlace();
        }

        MNE_COMPARE(static_cast<int>(cppMap.rows()), static_cast<int>(pyMapping.rows()));
        MNE_COMPARE(static_cast<int>(cppMap.cols()), static_cast<int>(pyMapping.cols()));

        int nFail = 0;
        double maxRelErr = compareMatrices(cppMap, pyMapping, 0.05, 1e-20,
                                           "helmet_mapping", nFail);
        double failRate = static_cast<double>(nFail) / (cppMap.rows() * cppMap.cols());
        Log::debug("Mapping: maxRelErr= {} failures= {} of {} {}", maxRelErr, nFail, cppMap.rows() * cppMap.cols(), std::format("({:.4f}%)", failRate * 100.0));

        MNE_VERIFY2(failRate < 0.01,
                    std::format("Helmet mapping: {:.2f}% elements exceed 5% tolerance", failRate * 100.0));
    }

    // ── Compare mapped field over entire time span ───────────────────
    // Test the full end-to-end pipeline including baseline correction.
    // The C++ SensorFieldMapper now applies baseline correction in
    // setEvoked() (matching Python's baseline=(None, 0)).
    //
    // We apply C++ baseline correction to m_evoked, build channel picks,
    // compute mapped = mapping * data, and compare against Python.
    // This validates both the mapping matrix AND the baseline correction.
    //
    // An absolute tolerance floor scaled to peak signal is used so that
    // near-zero time points don't produce false passes or spurious failures.
    Log::debug("\n=== Helmet Mapped Field — Full Time Span ===");
    {
        // Apply baseline correction to a copy of the C++ evoked data
        // (matching SensorFieldMapper::setEvoked behavior)
        Evoked baselinedEvoked = m_evoked;
        float tmin = baselinedEvoked.times.size() > 0
            ? baselinedEvoked.times(0)
            : 0.0f;
        if (tmin < 0.0f) {
            std::pair<float, float> bl(tmin, 0.0f);
            baselinedEvoked.applyBaselineCorrection(bl);
        }
        fflush(stdout); // ensure baseline message is visible before potential crash

        // Build channel pick indices: Python ch_names → C++ evoked rows
        std::vector<int> pick;
        for (const std::string& pyName : helmetChNames) {
            const int idx = mne::index_of(baselinedEvoked.info.ch_names, mne::trimmed(pyName));
            MNE_VERIFY2(idx >= 0,
                        std::format("Channel '{}' not found", pyName));
            pick.push_back(idx);
        }

        // Verify dimensions before matrix multiplication to avoid
        // silent crashes in Release builds (Eigen doesn't bounds-check)
        Log::debug("Picks: {} mapping cols: {} mapping rows: {} pyMappedAll rows: {}", pick.size(), cppMapping->cols(), cppMapping->rows(), pyMappedAll.rows());
        MNE_COMPARE(pick.size(), cppMapping->cols());
        MNE_COMPARE(static_cast<int>(cppMapping->rows()),
                    static_cast<int>(pyMappedAll.rows()));

        const int nTimes = std::min(
            static_cast<int>(baselinedEvoked.data.cols()),
            static_cast<int>(pyMappedAll.cols()));
        MNE_VERIFY(nTimes > 0);

        // Compute C++ mapped fields for ALL times using baselined C++ data
        const int nVerts = cppMapping->rows();
        MatrixXd cppMappedAll(nVerts, nTimes);
        for (int t = 0; t < nTimes; ++t) {
            VectorXf cppMeas(pick.size());
            for (int i = 0; i < static_cast<int>(pick.size()); ++i)
                cppMeas(i) = static_cast<float>(
                    baselinedEvoked.data(pick[i], t));
            cppMappedAll.col(t) = ((*cppMapping) * cppMeas).cast<double>();
        }

        const double cppPeak = cppMappedAll.cwiseAbs().maxCoeff();
        const double pyPeak = pyMappedAll.leftCols(nTimes).cwiseAbs().maxCoeff();
        const double peak = std::max(cppPeak, pyPeak);
        Log::debug("Global peak: C++= {} Py= {}", cppPeak, pyPeak);

        // ── Temporal correlation check ─────────────────────────────────
        // At representative vertices, the time course of C++ mapped
        // values should correlate highly with Python (> 0.95).
        double minCorr = 1.0;
        for (int v = 0; v < nVerts; v += 10) {
            VectorXd cppTrace = cppMappedAll.row(v).transpose();
            VectorXd pyTrace = pyMappedAll.row(v).head(nTimes).transpose();

            double cppMean = cppTrace.mean();
            double pyMean = pyTrace.mean();
            VectorXd cppC = cppTrace.array() - cppMean;
            VectorXd pyC = pyTrace.array() - pyMean;
            double num = cppC.dot(pyC);
            double den = std::sqrt(cppC.squaredNorm() * pyC.squaredNorm());
            double corr = (den > 0.0) ? (num / den) : 0.0;
            minCorr = std::min(minCorr, corr);
        }
        Log::debug("Temporal correlation (min over vertices): {}", minCorr);
        MNE_VERIFY2(minCorr > 0.95,
                    std::format("Temporal correlation too low: {:.4f} (field not evolving correctly)", minCorr));

        // ── Element-wise absolute comparison ───────────────────────────
        const double absTol = 0.05 * peak;
        const double skipThr = 0.01 * peak;

        int totalChecked = 0;
        int totalFail = 0;
        double maxAbsErr = 0.0;

        for (int t = 0; t < nTimes; ++t) {
            for (int v = 0; v < nVerts; ++v) {
                double cppVal = cppMappedAll(v, t);
                double pyVal = pyMappedAll(v, t);
                double absErr = std::abs(cppVal - pyVal);

                if (std::abs(cppVal) < skipThr && std::abs(pyVal) < skipThr)
                    continue;

                ++totalChecked;
                maxAbsErr = std::max(maxAbsErr, absErr);
                if (absErr > absTol)
                    ++totalFail;
            }
        }

        double failRate = (totalChecked > 0)
            ? static_cast<double>(totalFail) / totalChecked
            : 0.0;
        Log::debug("Checked: {} failures: {} {} maxAbsErr: {} absTol: {}", totalChecked, totalFail, std::format("({:.4f}%)", failRate * 100.0), maxAbsErr, absTol);

        MNE_VERIFY2(failRate < 0.01,
                    std::format("Helmet time-span: {:.2f}% elements exceed absolute tolerance ({})", failRate * 100.0, absTol));

        // ── Temporal evolution check: baseline correction IS essential ──
        // Without baseline correction, the DC offset dominates and the
        // mapped field appears nearly static ("only slightly wobbling").
        // We verify this by computing temporal variation (coefficient of
        // variation = std/|mean|) with and without baseline and asserting
        // that baseline correction dramatically increases it.

        // Find t=0 index
        int t0idx = 0;
        for (int t = 0; t < nTimes; ++t) {
            if (baselinedEvoked.times(t) >= 0.0f) {
                t0idx = t;
                break;
            }
        }
        int nPost = nTimes - t0idx;

        // With baseline: compute mapped fields (already in cppMappedAll)
        double baselinedVarSum = 0.0;
        double baselinedAbsMeanSum = 0.0;
        for (int v = 0; v < nVerts; ++v) {
            VectorXd trace = cppMappedAll.block(v, t0idx, 1, nPost).transpose();
            double mu = trace.mean();
            double var = (trace.array() - mu).square().mean();
            baselinedVarSum += std::sqrt(var);
            baselinedAbsMeanSum += std::abs(mu);
        }

        // Without baseline: compute mapped fields from raw (non-baselined) data
        // Pre-compute all mapped fields in one pass to avoid O(nVerts²) cost
        MatrixXd rawMappedAll(nVerts, nPost);
        for (int t = t0idx; t < nTimes; ++t) {
            VectorXf rawMeas(pick.size());
            for (int i = 0; i < static_cast<int>(pick.size()); ++i)
                rawMeas(i) = static_cast<float>(m_evoked.data(pick[i], t));
            rawMappedAll.col(t - t0idx) = ((*cppMapping) * rawMeas).cast<double>();
        }

        double rawVarSum = 0.0;
        double rawAbsMeanSum = 0.0;
        for (int v = 0; v < nVerts; ++v) {
            VectorXd rawTrace = rawMappedAll.row(v).transpose();
            double mu = rawTrace.mean();
            double var = (rawTrace.array() - mu).square().mean();
            rawVarSum += std::sqrt(var);
            rawAbsMeanSum += std::abs(mu);
        }

        double baselinedCV = (baselinedAbsMeanSum > 0)
            ? baselinedVarSum / baselinedAbsMeanSum
            : 0.0;
        double rawCV = (rawAbsMeanSum > 0)
            ? rawVarSum / rawAbsMeanSum
            : 0.0;

        Log::debug("Post-stimulus coefficient of variation:");
        Log::debug("  With baseline:    CV = {}", baselinedCV);
        Log::debug("  Without baseline: CV = {}", rawCV);
        Log::debug("  Ratio (baselined/raw): {}", ((rawCV > 0) ? baselinedCV / rawCV : 0.0));

        // Without baseline correction, the DC offset makes the field
        // nearly static (rawCV is small).  With baseline, the CV should be
        // at least 3x larger because the temporal signal dominates.
        MNE_VERIFY2(baselinedCV > rawCV * 2.0,
                    std::format("Baseline correction not working: baselinedCV={:.4f} is not >> rawCV={:.4f}", baselinedCV, rawCV));

        // The baselined field must show meaningful temporal evolution
        MNE_VERIFY2(baselinedCV > 0.5,
                    std::format("Field not evolving: baselinedCV = {:.4f} (expected > 0.5)", baselinedCV));
    }

    Log::debug("\n=== Helmet Field Map Cross-Validation PASSED ===");
}

//=============================================================================================================

void TestFieldMap::cleanupTestCase()
{
    Log::debug("=== TestFieldMap complete ===");

    // Optionally remove reference files (keep them for debugging)
    // QDir(m_refDir).removeRecursively();
}

//=============================================================================================================

MNE_TEST_MAIN(TestFieldMap, MNE_TEST(testMegMapping), MNE_TEST(testEegMapping), MNE_TEST(testMappingProjectorVariants), MNE_TEST(testEegMappingApplySymmetry), MNE_TEST(testMultiEvokedMegMapping), MNE_TEST(testMultiEvokedEegMapping), MNE_TEST(testHelmetFieldMap))

#include <vector>
