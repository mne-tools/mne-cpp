//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_music_dipoles.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    fit_music_dipoles() (RAP-MUSIC, TRAP-MUSIC) against MNE-Python.
 *
 * The expected dipoles were generated with MNE-Python 1.11 (data/make_music_oracle.py, music_oracle.json):
 * mne.beamformer.rap_music and mne.beamformer.trap_music of the 'Left Auditory' response of the MNE sample data
 * (baseline (None, 0), cropped to 50-150 ms, the good MEG channels) with sample_audvis-cov.fif and
 * sample_audvis-meg-eeg-oct-6-fwd.fif, as MNE-Python's examples plot_rap_music.py and plot_trap_music.py: two dipoles
 * of each, three of TRAP-MUSIC (whose truncation shows only from the third) and two of RAP-MUSIC on the forward
 * solution with fixed orientations. Every dipole's source, position, orientation, amplitude and goodness of fit at
 * every time, the subspace correlation of its scan and the variance the dipoles explain are compared.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked.h>
#include <mne/fwd/forward.h>
#include <mne/inv/rap_music/music_dipoles.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/io/fiff/fiff_evoked_io.h>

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
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

std::filesystem::path sample(const char* file)
{
    return resource_path("data") / "MNE-sample-data" / "MEG" / "sample" / file;
}

JSONDocument read_oracle()
{
    std::ifstream in(MUSIC_ORACLE_FILE);
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

double largest_difference(const Eigen::RowVectorXd& actual, const JSONValue& expected, double scale)
{
    const JSONArray values = expected.to_array(JSONArray());
    if (static_cast<Eigen::Index>(values.size()) != actual.size()) {
        return 1e30;
    }
    double largest = 0.0;
    for (Eigen::Index i = 0; i < actual.size(); ++i) {
        largest = std::max(largest, std::abs(actual(i) * scale - values.at(static_cast<std::size_t>(i)).to_double()));
    }
    return largest;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestInvMusicDipoles
 *
 * @brief Tests fit_music_dipoles() on the left auditory response of the MNE sample data against MNE-Python.
 */
class TestInvMusicDipoles
{
public:
    void initTestCase();
    void testScans();
    void testRefused();

private:
    void compare(const std::string& key, const Forward& fwd, MusicScan scan);

    JSONDocument m_oracle;
    Evoked m_evoked;
    Covariance m_noiseCov;
    Forward m_free;
    Forward m_fixed;
};

//=============================================================================================================

void TestInvMusicDipoles::initTestCase()
{
    m_oracle = read_oracle();
    MNE_VERIFY(m_oracle["scans"].is_object());
    // As mne.read_evokeds(baseline=(None, 0)).crop(0.05, 0.15); the forward solution's MEG channels are scanned
    Evoked evoked = read_evoked(sample("sample_audvis-ave.fif"), 0).value();
    std::pair<float, float> baseline{evoked.times(0), 0.0f};
    evoked.applyBaselineCorrection(baseline);
    m_evoked = evoked.crop(m_oracle["tmin"].to_double(), m_oracle["tmax"].to_double()).value();
    MNE_COMPARE(m_evoked.comment, m_oracle["condition"].to_std_string());
    m_noiseCov = read_cov(sample("sample_audvis-cov.fif")).value();
    m_free = Forward(sample("sample_audvis-meg-eeg-oct-6-fwd.fif")).pick_types(true, false);
    Forward::ReadOptions fixed;
    fixed.force_fixed = true;
    fixed.surf_ori = true;
    m_fixed = Forward(sample("sample_audvis-meg-eeg-oct-6-fwd.fif"), fixed).pick_types(true, false);
    MNE_VERIFY(!m_free.isFixedOrient() && m_fixed.isFixedOrient());
}

//=============================================================================================================

void TestInvMusicDipoles::compare(const std::string& key, const Forward& fwd, MusicScan scan)
{
    const JSONValue want = m_oracle["scans"][key];
    const int nDipoles = static_cast<int>(want["n_dipoles"].to_integer());
    int reported = 0;
    const Expected<MusicDipoles> found = fit_music_dipoles(fwd, m_evoked, m_noiseCov, nDipoles, scan, [&reported](double fraction) {
        reported += fraction >= 0.0 && fraction <= 1.0 ? 1 : 1000;
        return true;
    });
    MNE_VERIFY2(found.has_value(), found ? "" : found.error().what());
    MNE_VERIFY(reported > nDipoles && reported < 1000);
    MNE_COMPARE(static_cast<std::int64_t>(found->channels.size()), want["channels"].to_integer());
    MNE_VERIFY(largest_difference(found->times, m_oracle["times_ms"], 1000.0) < 1e-3);
    std::printf("%s: explained %.6f %% (MNE-Python %.6f %%)\n", key.c_str(), found->explained, want["explained_percent"].to_double());
    MNE_VERIFY(std::abs(found->explained - want["explained_percent"].to_double()) < 1e-4);
    const JSONArray dipoles = want["dipoles"].to_array();
    MNE_COMPARE(found->dipoles.size(), dipoles.size());
    for (std::size_t k = 0; k < dipoles.size() && k < found->dipoles.size(); ++k) {
        const MusicDipole& dipole = found->dipoles[k];
        const JSONValue expected = dipoles.at(k);
        MNE_COMPARE(static_cast<std::int64_t>(dipole.source), expected["source"].to_integer());
        const JSONArray position = expected["pos_head_mm"].to_array();
        const JSONArray orientation = expected["ori"].to_array();
        double positionError = 0.0;
        double orientationError = 0.0;
        for (Eigen::Index c = 0; c < 3; ++c) {
            positionError = std::max(positionError, std::abs(dipole.position(c) * 1000.0 - position.at(static_cast<std::size_t>(c)).to_double()));
            orientationError = std::max(orientationError, std::abs(dipole.orientation(c) - orientation.at(static_cast<std::size_t>(c)).to_double()));
        }
        const double peak = std::abs(expected["peak"]["amplitude_nam"].to_double());
        const double amplitudeError = largest_difference(dipole.amplitude, expected["amplitude_nam"], 1e9);
        const double gofError = largest_difference(dipole.gof, expected["gof"], 1.0);
        std::printf("  dipole %zu: source %d, correlation %.9f (%.9f), position %.2e mm, orientation %.2e, amplitude %.2e nAm of %.1f, gof %.2e %%\n", k,
                    dipole.source, dipole.correlation, expected["correlation"].to_double(), positionError, orientationError, amplitudeError, peak, gofError);
        MNE_VERIFY(std::abs(dipole.correlation - expected["correlation"].to_double()) < 1e-6);
        MNE_VERIFY(positionError < 1e-4);
        MNE_VERIFY(orientationError < 1e-5);
        MNE_VERIFY(amplitudeError < 1e-5 * peak);
        MNE_VERIFY(gofError < 1e-4);
    }
}

//=============================================================================================================

void TestInvMusicDipoles::testScans()
{
    MNE_COMPARE(music_scan_name(MusicScan::Rap), std::string_view("rap_music"));
    MNE_COMPARE(music_scan_name(MusicScan::Trap), std::string_view("trap_music"));
    compare("rap_music", m_free, MusicScan::Rap);
    compare("trap_music", m_free, MusicScan::Trap);
    compare("trap_music_3", m_free, MusicScan::Trap);
    compare("rap_music_fixed", m_fixed, MusicScan::Rap);
}

//=============================================================================================================

void TestInvMusicDipoles::testRefused()
{
    // Out of range, surface-oriented with free orientations, no shared channel, cancelled
    MNE_COMPARE(fit_music_dipoles(m_free, m_evoked, m_noiseCov, 0, MusicScan::Rap).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(fit_music_dipoles(m_free, m_evoked, m_noiseCov, 400, MusicScan::Rap).error().code, ErrorCode::InvalidArgument);
    Forward surface = m_free;
    surface.convert_to_surf_ori();
    MNE_VERIFY(surface.surf_ori);
    MNE_COMPARE(fit_music_dipoles(surface, m_evoked, m_noiseCov, 2, MusicScan::Rap).error().code, ErrorCode::InvalidArgument);
    const Forward eeg = Forward(sample("sample_audvis-meg-eeg-oct-6-fwd.fif")).pick_types(false, true);
    const Evoked meg = m_evoked.pick_channels(m_free.sol.row_names);
    MNE_COMPARE(fit_music_dipoles(eeg, meg, m_noiseCov, 2, MusicScan::Rap).error().code, ErrorCode::InvalidArgument);
    Forward broken = m_free;
    broken.source_rr.conservativeResize(broken.source_rr.rows() - 1, Eigen::NoChange);
    MNE_COMPARE(fit_music_dipoles(broken, m_evoked, m_noiseCov, 2, MusicScan::Rap).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(fit_music_dipoles(m_free, m_evoked, m_noiseCov, 2, MusicScan::Trap, [](double) { return false; }).error().code, ErrorCode::Cancelled);
    MNE_COMPARE(fit_music_dipoles(m_free, m_evoked, m_noiseCov, 1, MusicScan::Trap, [](double fraction) { return fraction < 1.0; }).error().code, ErrorCode::Cancelled);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestInvMusicDipoles, MNE_TEST(testScans), MNE_TEST(testRefused))
