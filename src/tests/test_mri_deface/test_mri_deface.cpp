//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mri_deface.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    deface_mri() against mne_bids.deface_mri.
 *
 * The expected voxels were generated with MNE-BIDS 0.21.0 and MNE-Python 1.13.2 (data/make_deface_oracle.py,
 * deface_oracle.json): mne_bids.deface_mri of the T1 of the MNE sample subject with its MNI fiducials as landmarks,
 * for the default offset and theta and for 10 mm and 30 degrees. Every one of the 16.8 million voxels is compared;
 * where (D45): the nasion is blacked out, the frontal head 3 cm behind it, the centre of the head and the ears are not.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/error.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/mri/mri_deface.h>
#include <mne/mri/mri_volume.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

JSONDocument read_oracle()
{
    std::ifstream in(DEFACE_ORACLE_FILE);
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

/** Bit @p k of a row of hexadecimal digits (most significant bit first). */
bool bit(const std::string& row, int k)
{
    const char digit = row[static_cast<std::size_t>(k / 4)];
    const int value = digit <= '9' ? digit - '0' : digit - 'a' + 10;
    return ((value >> (3 - k % 4)) & 1) != 0;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMriDeface
 *
 * @brief Tests deface_mri() against MNE-BIDS.
 */
class TestMriDeface
{
public:
    void initTestCase();
    void testDeface();
    void testRefused();

private:
    JSONDocument m_oracle;
    MRIVolume m_t1;
    Eigen::Matrix3d m_landmarks;
};

//=============================================================================================================

void TestMriDeface::initTestCase()
{
    m_oracle = read_oracle();
    MNE_VERIFY(m_t1.read((resource_path("data") / "MNE-sample-data" / "subjects" / "sample" / "mri" / "T1.mgz").string()));
    const JSONArray& landmarks = m_oracle["landmarks"].to_array();
    for (Eigen::Index r = 0; r < 3; ++r) {
        for (Eigen::Index c = 0; c < 3; ++c) {
            m_landmarks(r, c) = landmarks.at(static_cast<std::size_t>(r)).to_array().at(static_cast<std::size_t>(c)).to_double();
        }
    }
    const JSONArray& shape = m_oracle["shape"].to_array();
    MNE_COMPARE(static_cast<std::int64_t>(m_t1.dimX()), shape.at(0).to_integer());
    MNE_COMPARE(static_cast<std::int64_t>(m_t1.dimY()), shape.at(1).to_integer());
    MNE_COMPARE(static_cast<std::int64_t>(m_t1.dimZ()), shape.at(2).to_integer());
}

//=============================================================================================================

void TestMriDeface::testDeface()
{
    const std::vector<float> original = m_t1.voxelDataAsFloat();
    double originalSum = 0.0;
    for (const float v : original) {
        originalSum += v;
    }
    MNE_COMPARE(originalSum, m_oracle["t1_sum"].to_double());
    const int nx = m_t1.dimX();
    const int ny = m_t1.dimY();
    const int nz = m_t1.dimZ();
    for (const JSONValue& entry : m_oracle["cases"].to_array()) {
        const Expected<std::vector<float>> defaced = deface_mri(m_t1, m_landmarks, static_cast<int>(entry["offset"].to_integer()), entry["theta"].to_double());
        MNE_VERIFY2(defaced.has_value(), defaced ? "" : defaced.error().what());
        const JSONArray& plane = entry["plane"].to_array();
        std::int64_t differ = 0;
        std::int64_t blackedOut = 0;
        double sum = 0.0;
        std::size_t index = 0;
        for (int k = 0; k < nz; ++k) {
            for (int j = 0; j < ny; ++j) {
                const bool masked = bit(plane.at(static_cast<std::size_t>(j)).to_std_string(), k);
                for (int i = 0; i < nx; ++i, ++index) {
                    const float want = masked ? 0.0f : original[index];
                    differ += (*defaced)[index] == want ? 0 : 1;
                    blackedOut += masked ? 1 : 0;
                    sum += (*defaced)[index];
                }
            }
        }
        std::printf("offset %lld mm, theta %g: %lld voxels blacked out (MNE-BIDS %lld), %lld differ, sum %.0f (%.0f)\n",
                    static_cast<long long>(entry["offset"].to_integer()),
                    entry["theta"].to_double(),
                    static_cast<long long>(blackedOut),
                    static_cast<long long>(entry["blacked_out"].to_integer()),
                    static_cast<long long>(differ),
                    sum,
                    entry["defaced_sum"].to_double());
        MNE_COMPARE(differ, std::int64_t{0});
        MNE_COMPARE(blackedOut, entry["blacked_out"].to_integer());
        MNE_COMPARE(sum, entry["defaced_sum"].to_double());
        // Where: the nasion is blacked out, the centre of the volume and both pre-auricular points are not
        const auto at = [nx, ny](const Eigen::Vector3d& voxel) {
            return static_cast<std::size_t>(std::lround(voxel(0))) + static_cast<std::size_t>(nx) * (static_cast<std::size_t>(std::lround(voxel(1))) + static_cast<std::size_t>(ny) * static_cast<std::size_t>(std::lround(voxel(2))));
        };
        const std::size_t centre = static_cast<std::size_t>(nx / 2) + static_cast<std::size_t>(nx) * (static_cast<std::size_t>(ny / 2) + static_cast<std::size_t>(ny) * static_cast<std::size_t>(nz / 2));
        // (the third voxel axis of the conformed T1 points anterior: 30 voxels behind the nasion is the frontal head)
        const Eigen::Vector3d nasion = m_landmarks.row(1).transpose();
        const Eigen::Vector3d behind = nasion - Eigen::Vector3d(0.0, 0.0, 30.0);
        MNE_VERIFY((*defaced)[at(nasion)] == 0.0f);
        MNE_VERIFY((*defaced)[at(behind)] == original[at(behind)] && original[at(behind)] != 0.0f);
        MNE_VERIFY((*defaced)[centre] == original[centre] && original[centre] != 0.0f);
        MNE_VERIFY((*defaced)[at(m_landmarks.row(0).transpose())] == original[at(m_landmarks.row(0).transpose())]);
        MNE_VERIFY((*defaced)[at(m_landmarks.row(2).transpose())] == original[at(m_landmarks.row(2).transpose())]);
    }
}

//=============================================================================================================

void TestMriDeface::testRefused()
{
    MNE_COMPARE(deface_mri(m_t1, m_landmarks, -5, 90.0).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(deface_mri(m_t1, m_landmarks, -5, -1.0).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(deface_mri(MRIVolume(), m_landmarks).error().code, ErrorCode::InvalidArgument);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMriDeface, MNE_TEST(testDeface), MNE_TEST(testRefused))
