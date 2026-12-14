//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_channels_meg_canonical_info.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_meg_canonical_info() against mne.channels.read_meg_canonical_info.
 *
 * The expected channels were generated with MNE-Python 1.13.2 (data/make_canonical_oracle.py, canonical_oracle.json):
 * every channel of the canonical Neuromag 306, CTF 151 and CTF 275 sensor sets (name, kind, coil type, unit, unit
 * multiplier, calibration, range, coordinate frame, position and orientation), the sampling frequency and the device
 * to head transform. Where (D45): every sensor sits on a helmet 6 to 15 cm from the device origin with its normal
 * pointing away from the head.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/channels/meg_canonical_info.h>
#include <mne/core/channel_info.h>
#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

JSONDocument read_oracle()
{
    std::ifstream in(CANONICAL_ORACLE_FILE);
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestChannelsMegCanonicalInfo
 *
 * @brief Tests the canonical MEG sensor sets against MNE-Python.
 */
class TestChannelsMegCanonicalInfo
{
public:
    void initTestCase();
    void testSystems();
    void testRefused();

private:
    JSONDocument m_oracle;
};

//=============================================================================================================

void TestChannelsMegCanonicalInfo::initTestCase()
{
    m_oracle = read_oracle();
    MNE_VERIFY(m_oracle["systems"].is_object());
}

//=============================================================================================================

void TestChannelsMegCanonicalInfo::testSystems()
{
    for (const char* system : {"neuromag", "ctf151", "ctf275"}) {
        const JSONValue& expected = m_oracle["systems"][system];
        const Expected<Info> info = read_meg_canonical_info(system);
        MNE_VERIFY2(info.has_value(), info ? "" : info.error().what());
        const JSONArray& chs = expected["chs"].to_array();
        MNE_COMPARE(static_cast<std::size_t>(info->nchan), chs.size());
        MNE_COMPARE(info->chs.size(), chs.size());
        MNE_COMPARE(static_cast<double>(info->sfreq), expected["sfreq"].to_double());
        MNE_VERIFY((info->dev_head_t.trans - Eigen::Matrix4f::Identity()).cwiseAbs().maxCoeff() == 0.0f);
        int fieldsDiffer = 0;
        double locError = 0.0;
        double nearest = 1.0;
        double farthest = 0.0;
        int inward = 0;
        for (std::size_t k = 0; k < chs.size() && k < info->chs.size(); ++k) {
            const ChannelInfo& channel = info->chs[k];
            const JSONValue& want = chs.at(k);
            fieldsDiffer += channel.ch_name == want["name"].to_std_string() && info->ch_names[k] == channel.ch_name && channel.kind == want["kind"].to_integer() && channel.chpos.coil_type == want["coil_type"].to_integer() && channel.unit == want["unit"].to_integer() && channel.unit_mul == want["unit_mul"].to_integer() && channel.cal == want["cal"].to_double() && channel.range == want["range"].to_double() && channel.coord_frame == want["coord_frame"].to_integer()
                ? 0
                : 1;
            const JSONArray& loc = want["loc"].to_array();
            const Eigen::Vector3f* parts[4] = {&channel.chpos.r0, &channel.chpos.ex, &channel.chpos.ey, &channel.chpos.ez};
            for (std::size_t i = 0; i < 12; ++i) {
                locError = std::max(locError, std::abs(static_cast<double>((*parts[i / 3])(static_cast<Eigen::Index>(i % 3))) - loc.at(i).to_double()));
            }
            const double radius = channel.chpos.r0.cast<double>().norm();
            nearest = std::min(nearest, radius);
            farthest = std::max(farthest, radius);
            inward += channel.chpos.r0.dot(channel.chpos.ez) > 0.0f ? 0 : 1;
        }
        std::printf("%s: %zu channels, %d with other fields, positions and orientations within %.1e, %.3f to %.3f m from the origin, %d normals inward\n",
                    system,
                    info->chs.size(),
                    fieldsDiffer,
                    locError,
                    nearest,
                    farthest,
                    inward);
        MNE_COMPARE(fieldsDiffer, 0);
        MNE_VERIFY(locError < 1e-7);
        MNE_VERIFY(nearest > 0.06 && farthest < 0.15);
        MNE_COMPARE(inward, 0);
    }
}

//=============================================================================================================

void TestChannelsMegCanonicalInfo::testRefused()
{
    MNE_COMPARE(read_meg_canonical_info("kit").error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(read_meg_canonical_info("").error().code, ErrorCode::InvalidArgument);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestChannelsMegCanonicalInfo, MNE_TEST(testSystems), MNE_TEST(testRefused))
