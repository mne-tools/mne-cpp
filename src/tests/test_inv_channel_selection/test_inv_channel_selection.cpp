//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_channel_selection.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Channel matching for minimum-norm estimates and dipole fitting, filter and covariance settings.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/channels/channel_selection.h>
#include <mne/inv/dipole_fit/detail/filtered_raw_reader.h>
#include <mne/inv/dipole_fit/dipole_fit_filter_settings.h>
#include <mne/core/covariance_description.h>
#include <mne/core/constants.h>
#include <mne/core/evoked.h>
#include <mne/core/named_matrix.h>
#include <mne/core/raw.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/inv/inv_convenience.h>
#include <mne/inv/inverse_operator.h>
#include <mne/inv/minimum_norm/minimum_norm.h>
#include <mne/inv/minimum_norm/snr_estimate.h>
#include <mne/inv/source_estimate.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>
#include <string>

using namespace mne;

namespace
{

// One fixed source per magnetometer. Single-trial noise: 20 and 40 fT; source standard deviations: 10 and 20 nA m.
InverseOperator diagonal_inverse()
{
    InverseOperator inv;
    inv.nave = 1;
    inv.nchan = inv.nsource = 2;
    inv.source_ori = FIFFV_MNE_FIXED_ORI;
    inv.coord_frame = FIFFV_COORD_HEAD;
    inv.units = FIFF_UNIT_AM;
    inv.noise_cov.names = {"MEG0111", "MEG0121"};
    inv.noise_cov.diag = inv.source_cov.diag = true;
    inv.noise_cov.dim = inv.source_cov.dim = 2;
    inv.noise_cov.data = Eigen::Vector2d(4e-28, 16e-28);
    inv.source_cov.data = Eigen::Vector2d(1e-16, 4e-16);
    inv.sing = Eigen::Vector2d(2, 1);
    inv.eigen_fields = NamedMatrix(2, 2, {}, inv.noise_cov.names, Eigen::Matrix2d::Identity());
    inv.eigen_leads = NamedMatrix(2, 2, {}, {}, Eigen::Matrix2d::Identity());
    inv.source_nn = Eigen::MatrixXf::Zero(2, 3);
    for (int h = 0; h < 2; ++h) {
        SourceSpaceHemisphere hemi;
        hemi.id = h == 0 ? FIFFV_MNE_SURF_LEFT_HEMI : FIFFV_MNE_SURF_RIGHT_HEMI;
        hemi.coord_frame = inv.coord_frame;
        hemi.np = 8;
        const int vertex = h == 0 ? 3 : 7;
        hemi.update_inuse(Eigen::VectorXi::Unit(hemi.np, vertex));
        hemi.rr = SourceSpaceHemisphere::PointsT::Zero(hemi.np, 3);
        hemi.nn = SourceSpaceHemisphere::NormalsT::Zero(hemi.np, 3);
        hemi.rr.row(vertex) << (h == 0 ? -0.04f : 0.04f), -0.02f, 0.03f;
        hemi.nn(vertex, 2) = 1;
        inv.source_nn.row(h) = hemi.nn.row(vertex);
        inv.src.append(hemi);
    }
    return inv;
}

Evoked permuted_evoked()
{
    Evoked evoked;
    evoked.nave = 4;
    evoked.info.sfreq = 500;
    evoked.info.ch_names = {"MEG 0121", "STI 014", "MEG 0111"};
    evoked.info.nchan = 3;
    for (const auto& name : evoked.info.ch_names) {
        ChannelInfo channel;
        channel.ch_name = name;
        channel.kind = name == "STI 014" ? FIFFV_STIM_CH : FIFFV_MEG_CH;
        channel.unit = name == "STI 014" ? FIFF_UNIT_NONE : FIFF_UNIT_T;
        evoked.info.chs.push_back(channel);
    }
    evoked.times = Eigen::RowVector2f(-0.002f, 0.0f);
    evoked.data.resize(3, 2);
    evoked.data << 60e-15, -100e-15, 1, 0, -10e-15, 20e-15;
    return evoked;
}

} // namespace

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestMNEChannelSelection
{
public:
    //=========================================================================================================
    // detail::FilteredRawReader::match_channels tests
    //=========================================================================================================

    void testMatchChannels()
    {
        std::vector<mne::ChannelInfo> chs(4);
        chs[0].ch_name = "MEG0113";
        chs[0].kind = FIFFV_MEG_CH;
        chs[1].ch_name = "EEG 001-REF";
        chs[1].kind = FIFFV_EEG_CH;
        chs[2].ch_name = "eog";
        chs[2].kind = FIFFV_EOG_CH;
        chs[3].ch_name = "STI 014";
        chs[3].kind = FIFFV_STIM_CH;

        // Like MNE-C, a channel matches ignoring case and its own spaces, and by the part of a name before a dash
        const ChannelSelection sel{"fit", {"MEG 0113", "EEG 001", "EOG", "MISSING"}};
        MNE_COMPARE(detail::FilteredRawReader::match_channels(sel, chs), Eigen::Vector4i(0, 1, 2, -1));

        // The spaces of the recorded name are kept, as in MNE-C
        chs[0].ch_name = "MEG 0113";
        MNE_COMPARE(detail::FilteredRawReader::match_channels(ChannelSelection{"fit", {"MEG0113"}}, chs), Eigen::VectorXi::Constant(1, -1));

        // An exact match wins over a match before a dash; an empty selection picks nothing
        chs[2].ch_name = "EEG 001";
        MNE_COMPARE(detail::FilteredRawReader::match_channels(ChannelSelection{"fit", {"eeg 001"}}, chs), Eigen::VectorXi::Constant(1, 2));
        MNE_COMPARE(detail::FilteredRawReader::match_channels(ChannelSelection{}, chs).size(), 0);
    }

    void testMinimumNormChannelOrder()
    {
        const Evoked evoked = permuted_evoked();
        MinimumNorm solver(diagonal_inverse(), 1.0f, "MNE");
        const auto stc = solver.calculateInverse(evoked);
        // At nave=4 the whitened rows are (-1,2) and (3,-5). With lambda²=1, multiply by
        // (5,10) nA m times (2/5,1/2) respectively, retaining the signs of the fixed currents.
        const Eigen::Matrix2d currents{{-2, 4}, {15, -25}};
        MNE_VERIFY(stc.data.isApprox(currents * 1e-9, 1e-12));
        MNE_VERIFY(stc.times.isApprox(evoked.times, 1e-6f));
        MNE_COMPARE(stc.nVerticesLh, 1);
        MNE_VERIFY(stc.vertices == std::vector<VertexIndex>({VertexIndex(3), VertexIndex(7)}));
        Eigen::Index row = 0, sample = 0;
        stc.data.cwiseAbs().maxCoeff(&row, &sample);
        MNE_COMPARE(sample, 1);
        const auto peak = solver.getSourceSpace().locate(SourceIndex(static_cast<int>(row)));
        MNE_VERIFY(peak.has_value());
        MNE_COMPARE(peak->hemi, 1);
        MNE_COMPARE(peak->vertex.value(), 7);
        MNE_COMPARE(peak->position.frame(), FIFFV_COORD_HEAD);
        MNE_VERIFY(peak->position.r().isApprox(Eigen::Vector3f(0.04f, -0.02f, 0.03f)));
    }

    void testInverseSensorPrediction()
    {
        MinimumNorm solver(diagonal_inverse(), 1.0f, "MNE");
        // Power SNR 2.5 gives lambda²=1, hence the predicted fractions 4/5 and 1/2 in inverse order.
        const auto estimate = solver.estimateSNR(permuted_evoked(), 2.5);
        const Eigen::Matrix2d predicted{{-8, 16}, {30, -50}};
        MNE_VERIFY(estimate.predicted.isApprox(predicted * 1e-15, 1e-12));
        MNE_VERIFY(estimate.SNR.isApprox(Eigen::Vector2d(5, 14.5), 1e-12));
        const auto snr = estimate_snr(permuted_evoked(), diagonal_inverse());
        MNE_VERIFY(snr.first.isApprox(Eigen::Vector2d(std::sqrt(5.0), std::sqrt(14.5)), 1e-12));
    }

    void testRawInverseChannelOrder()
    {
        struct Recording final : RawSource
        {
            bool read_segment(const Raw&, Eigen::MatrixXd& data, Eigen::MatrixXd&, Eigen::SparseMatrix<double>&,
                              std::int32_t, std::int32_t, const Eigen::RowVectorXi& sel, bool) const override
            {
                data = permuted_evoked().data(sel, Eigen::placeholders::all);
                return true;
            }
        };
        Raw raw;
        raw.info = permuted_evoked().info;
        raw.first_samp = 10;
        raw.last_samp = 11;
        raw.source = std::make_unique<Recording>();
        const auto stc = apply_inverse_raw(raw, diagonal_inverse(), 1.0f, "MNE");
        // Changing nave scales noise and current standard deviations equally: the MNE currents are unchanged.
        const Eigen::Matrix2d currents{{-2, 4}, {15, -25}};
        MNE_VERIFY(stc.data.isApprox(currents * 1e-9, 1e-12));
        MNE_VERIFY(stc.times.isApprox(Eigen::RowVector2f(0.020f, 0.022f), 1e-6f));
    }

    void testWeightedEigenleads()
    {
        auto inv = diagonal_inverse();
        inv.eigen_leads_weighted = true;
        inv.eigen_leads.data.diagonal() = Eigen::Vector2d(10e-9, 20e-9);
        const Evoked evoked = permuted_evoked();
        MinimumNorm solver(inv, 1.0f, "MNE");
        const Eigen::Matrix2d currents{{-2, 4}, {15, -25}};
        MNE_VERIFY(solver.calculateInverse(evoked).data.isApprox(currents * 1e-9, 1e-12));
        // For independent sources dSPM is the signed whitened field; sLORETA divides it by sqrt(1 + s²/lambda²).
        solver.setMethod("dSPM");
        Eigen::Matrix2d expected{{-1, 2}, {3, -5}};
        MNE_VERIFY(solver.calculateInverse(evoked).data.isApprox(expected, 1e-12));
        solver.setMethod("sLORETA");
        expected.row(0) /= std::sqrt(5.0);
        expected.row(1) /= std::sqrt(2.0);
        MNE_VERIFY(solver.calculateInverse(evoked).data.isApprox(expected, 1e-12));
    }

    void testDiagonalELoreta()
    {
        auto inv = diagonal_inverse();
        inv.sing.setOnes();
        inv.source_cov.data.setConstant(1e-16);
        // Identical independent whitened gains give equal eLORETA weights. Trace normalization
        // makes both weighted gains unity, so at lambda²=1 the solution is half the unregularized current.
        MinimumNorm solver(inv, 1.0f, "eLORETA");
        const Eigen::Matrix2d expected{{-2.5, 5}, {7.5, -12.5}};
        MNE_VERIFY(solver.calculateInverse(permuted_evoked()).data.isApprox(expected * 1e-9, 1e-12));
    }

    void testNormalSelection()
    {
        auto inv = diagonal_inverse();
        inv.source_ori = FIFFV_MNE_FREE_ORI;
        inv.source_nn = Eigen::Matrix3f::Identity().replicate(2, 1);
        inv.source_cov.dim = 6;
        inv.source_cov.data = Eigen::VectorXd::Constant(6, 1e-16);
        inv.source_cov.data.bottomRows(3).setConstant(4e-16);
        inv.eigen_leads = NamedMatrix(6, 2, {}, {}, Eigen::MatrixXd::Zero(6, 2));
        inv.eigen_leads.data(2, 0) = inv.eigen_leads.data(5, 1) = 1.0;
        const auto evoked = permuted_evoked();
        MinimumNorm freeSolver(inv, 1.0f, "MNE");
        MNE_VERIFY(freeSolver.calculateInverse(evoked, true).empty());
        inv.orient_prior.dim = 6;
        inv.orient_prior.diag = true;
        inv.orient_prior.data = Eigen::Vector3d(0.2, 0.2, 1.0).replicate(2, 1);
        inv.source_cov.data.array() *= inv.orient_prior.data.array();
        MinimumNorm looseSolver(inv, 1.0f, "MNE");
        const Eigen::Matrix2d expected{{-2, 4}, {15, -25}};
        MNE_VERIFY(looseSolver.calculateInverse(evoked, true).data.isApprox(expected * 1e-9, 1e-12));
        MNE_VERIFY(looseSolver.calculateInverse(evoked).data.isApprox(expected.cwiseAbs() * 1e-9, 1e-12));
    }

    void testRejectedInverseInputs()
    {
        MinimumNorm solver(diagonal_inverse(), 1.0f, "MNE");
        Evoked evoked = permuted_evoked();
        MNE_VERIFY(!solver.calculateInverse(evoked).empty());
        MNE_VERIFY(solver.calculateInverse(evoked.data, -0.002f, 0.002f).empty());
        // Asking for a loose normal on a fixed operator must not silently reuse the previous kernel.
        MNE_VERIFY(solver.calculateInverse(evoked, true).empty());
        MNE_VERIFY(solver.getKernel().size() == 0);
        MNE_VERIFY(solver.calculateInverse(Eigen::Matrix2d::Identity(), -0.002f, 0.002f).empty());
        evoked.nave = 0;
        MNE_VERIFY(solver.calculateInverse(evoked).empty());
        MNE_VERIFY(solver.estimateSNR(evoked).SNR.size() == 0);
        evoked.nave = 4;
        evoked.info.ch_names[2] = evoked.info.chs[2].ch_name = "MEG 0131";
        MNE_VERIFY(estimate_snr(evoked, diagonal_inverse()).first.size() == 0);
        MNE_VERIFY(solver.calculateInverse(evoked).empty());
        MNE_VERIFY(solver.estimateSNR(evoked).SNR.size() == 0);
        evoked = permuted_evoked();
        auto duplicate = diagonal_inverse();
        duplicate.eigen_fields.col_names[1] = duplicate.noise_cov.names[1] = "MEG 0111";
        MNE_VERIFY(!duplicate.check_ch_names(evoked.info));
        evoked.data.conservativeResize(2, 2);
        MNE_VERIFY(solver.calculateInverse(evoked).empty());
    }

    //=========================================================================================================
    // DipoleFitFilterSettings tests
    //=========================================================================================================

    void testFilterDefDefaults()
    {
        DipoleFitFilterSettings filt;
        MNE_COMPARE(filt.filter_on, false);
        MNE_COMPARE(filt.size, 0);
        MNE_COMPARE(filt.taper_size, 0);
        MNE_COMPARE(filt.highpass, 0.0f);
        MNE_COMPARE(filt.highpass_width, 0.0f);
        MNE_COMPARE(filt.lowpass, 0.0f);
        MNE_COMPARE(filt.lowpass_width, 0.0f);
        MNE_COMPARE(filt.eog_highpass, 0.0f);
        MNE_COMPARE(filt.eog_highpass_width, 0.0f);
        MNE_COMPARE(filt.eog_lowpass, 0.0f);
        MNE_COMPARE(filt.eog_lowpass_width, 0.0f);
    }

    void testFilterDefBandpass()
    {
        DipoleFitFilterSettings filt;
        filt.filter_on = true;
        filt.size = 4096;
        filt.taper_size = 128;
        filt.highpass = 1.0f;
        filt.highpass_width = 0.5f;
        filt.lowpass = 40.0f;
        filt.lowpass_width = 5.0f;

        MNE_COMPARE(filt.filter_on, true);
        MNE_COMPARE(filt.size, 4096);
        MNE_COMPARE(filt.taper_size, 128);
        MNE_VERIFY(mne::test::fuzzy_compare(filt.highpass, 1.0f));
        MNE_VERIFY(mne::test::fuzzy_compare(filt.lowpass, 40.0f));
    }

    void testFilterDefEogFilter()
    {
        DipoleFitFilterSettings filt;
        // EOG channels often need different filter settings
        filt.eog_highpass = 0.1f;
        filt.eog_highpass_width = 0.05f;
        filt.eog_lowpass = 30.0f;
        filt.eog_lowpass_width = 3.0f;

        MNE_VERIFY(mne::test::fuzzy_compare(filt.eog_highpass, 0.1f));
        MNE_VERIFY(mne::test::fuzzy_compare(filt.eog_lowpass, 30.0f));
        // Verify main filter not affected
        MNE_COMPARE(filt.highpass, 0.0f);
        MNE_COMPARE(filt.lowpass, 0.0f);
    }

    //=========================================================================================================
    // CovDefinition / CovDescription tests
    //=========================================================================================================

    void testCovDefinitionDefaults()
    {
        CovDefinition covDef;
        MNE_VERIFY(covDef.events.empty());
        MNE_COMPARE(covDef.ignore, 0u);
        MNE_COMPARE(covDef.delay, 0.0f);
        MNE_VERIFY(mne::test::fuzzy_compare(covDef.tmin + 1.0f, -0.2f + 1.0f)); // Compare with offset to avoid near-zero issues
        MNE_COMPARE(covDef.tmax, 0.0f);
        MNE_COMPARE(covDef.bmin, 0.0f);
        MNE_COMPARE(covDef.bmax, 0.0f);
        MNE_COMPARE(covDef.doBaseline, false);
    }

    void testCovDefinitionAssignment()
    {
        CovDefinition covDef;
        covDef.events.push_back(1);
        covDef.events.push_back(2);
        covDef.events.push_back(3);
        covDef.tmin = -0.1f;
        covDef.tmax = 0.5f;
        covDef.bmin = -0.1f;
        covDef.bmax = 0.0f;
        covDef.doBaseline = true;

        MNE_COMPARE(covDef.events.size(), 3);
        MNE_COMPARE(covDef.events[0], 1u);
        MNE_COMPARE(covDef.doBaseline, true);
    }

    void testCovDescriptionDefaults()
    {
        CovDescription covDesc;
        MNE_VERIFY(covDesc.defs.empty());
        MNE_COMPARE(covDesc.removeSampleMean, true);
        MNE_COMPARE(covDesc.fixSkew, false);
        MNE_COMPARE(covDesc.filename, std::string());
        MNE_COMPARE(covDesc.eventFile, std::string());
        MNE_COMPARE(covDesc.logFile, std::string());
    }

    void testCovDescriptionMultipleDefs()
    {
        CovDescription covDesc;
        covDesc.filename = "/tmp/cov_out.fif";
        covDesc.removeSampleMean = false;

        CovDefinition def1;
        def1.events.push_back(1);
        def1.tmin = -0.2f;
        def1.tmax = 0.5f;
        def1.doBaseline = true;
        def1.bmin = -0.2f;
        def1.bmax = 0.0f;

        CovDefinition def2;
        def2.events.push_back(2);
        def2.events.push_back(3);
        def2.tmin = -0.1f;
        def2.tmax = 0.3f;

        covDesc.defs.push_back(def1);
        covDesc.defs.push_back(def2);

        MNE_COMPARE(covDesc.defs.size(), 2);
        MNE_COMPARE(covDesc.defs[0].events.size(), 1);
        MNE_COMPARE(covDesc.defs[1].events.size(), 2);
        MNE_COMPARE(covDesc.removeSampleMean, false);
    }
};

MNE_TEST_MAIN(TestMNEChannelSelection,
              MNE_TEST(testMatchChannels),
              MNE_TEST(testMinimumNormChannelOrder),
              MNE_TEST(testInverseSensorPrediction),
              MNE_TEST(testRawInverseChannelOrder),
              MNE_TEST(testWeightedEigenleads),
              MNE_TEST(testDiagonalELoreta),
              MNE_TEST(testNormalSelection),
              MNE_TEST(testRejectedInverseInputs),
              MNE_TEST(testFilterDefDefaults),
              MNE_TEST(testFilterDefBandpass),
              MNE_TEST(testFilterDefEogFilter),
              MNE_TEST(testCovDefinitionDefaults),
              MNE_TEST(testCovDefinitionAssignment),
              MNE_TEST(testCovDescriptionDefaults),
              MNE_TEST(testCovDescriptionMultipleDefs))
