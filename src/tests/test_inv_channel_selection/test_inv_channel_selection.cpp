//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_channel_selection.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Tests for the channel matching of FilteredRawReader, DipoleFitFilterSettings, and CovDescription data types.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/channels/channel_selection.h>
#include <mne/inv/dipole_fit/detail/filtered_raw_reader.h>
#include <mne/inv/dipole_fit/dipole_fit_filter_settings.h>
#include <mne/core/covariance_description.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

using namespace mne;

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestMNEChannelSelection : public QObject
{
    Q_OBJECT

private slots:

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
        QCOMPARE(detail::FilteredRawReader::match_channels(sel, chs), Eigen::Vector4i(0, 1, 2, -1));

        // The spaces of the recorded name are kept, as in MNE-C
        chs[0].ch_name = "MEG 0113";
        QCOMPARE(detail::FilteredRawReader::match_channels(ChannelSelection{"fit", {"MEG0113"}}, chs), Eigen::VectorXi::Constant(1, -1));

        // An exact match wins over a match before a dash; an empty selection picks nothing
        chs[2].ch_name = "EEG 001";
        QCOMPARE(detail::FilteredRawReader::match_channels(ChannelSelection{"fit", {"eeg 001"}}, chs), Eigen::VectorXi::Constant(1, 2));
        QCOMPARE(detail::FilteredRawReader::match_channels(ChannelSelection{}, chs).size(), 0);
    }

    //=========================================================================================================
    // DipoleFitFilterSettings tests
    //=========================================================================================================

    void testFilterDefDefaults()
    {
        DipoleFitFilterSettings filt;
        QCOMPARE(filt.filter_on, false);
        QCOMPARE(filt.size, 0);
        QCOMPARE(filt.taper_size, 0);
        QCOMPARE(filt.highpass, 0.0f);
        QCOMPARE(filt.highpass_width, 0.0f);
        QCOMPARE(filt.lowpass, 0.0f);
        QCOMPARE(filt.lowpass_width, 0.0f);
        QCOMPARE(filt.eog_highpass, 0.0f);
        QCOMPARE(filt.eog_highpass_width, 0.0f);
        QCOMPARE(filt.eog_lowpass, 0.0f);
        QCOMPARE(filt.eog_lowpass_width, 0.0f);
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

        QCOMPARE(filt.filter_on, true);
        QCOMPARE(filt.size, 4096);
        QCOMPARE(filt.taper_size, 128);
        QVERIFY(qFuzzyCompare(filt.highpass, 1.0f));
        QVERIFY(qFuzzyCompare(filt.lowpass, 40.0f));
    }

    void testFilterDefEogFilter()
    {
        DipoleFitFilterSettings filt;
        // EOG channels often need different filter settings
        filt.eog_highpass = 0.1f;
        filt.eog_highpass_width = 0.05f;
        filt.eog_lowpass = 30.0f;
        filt.eog_lowpass_width = 3.0f;

        QVERIFY(qFuzzyCompare(filt.eog_highpass, 0.1f));
        QVERIFY(qFuzzyCompare(filt.eog_lowpass, 30.0f));
        // Verify main filter not affected
        QCOMPARE(filt.highpass, 0.0f);
        QCOMPARE(filt.lowpass, 0.0f);
    }

    //=========================================================================================================
    // CovDefinition / CovDescription tests
    //=========================================================================================================

    void testCovDefinitionDefaults()
    {
        CovDefinition covDef;
        QVERIFY(covDef.events.empty());
        QCOMPARE(covDef.ignore, 0u);
        QCOMPARE(covDef.delay, 0.0f);
        QVERIFY(qFuzzyCompare(covDef.tmin + 1.0f, -0.2f + 1.0f)); // Compare with offset to avoid near-zero issues
        QCOMPARE(covDef.tmax, 0.0f);
        QCOMPARE(covDef.bmin, 0.0f);
        QCOMPARE(covDef.bmax, 0.0f);
        QCOMPARE(covDef.doBaseline, false);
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

        QCOMPARE(covDef.events.size(), 3);
        QCOMPARE(covDef.events[0], 1u);
        QCOMPARE(covDef.doBaseline, true);
    }

    void testCovDescriptionDefaults()
    {
        CovDescription covDesc;
        QVERIFY(covDesc.defs.empty());
        QCOMPARE(covDesc.removeSampleMean, true);
        QCOMPARE(covDesc.fixSkew, false);
        QCOMPARE(covDesc.filename, QString());
        QCOMPARE(covDesc.eventFile, QString());
        QCOMPARE(covDesc.logFile, QString());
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

        QCOMPARE(covDesc.defs.size(), 2);
        QCOMPARE(covDesc.defs[0].events.size(), 1);
        QCOMPARE(covDesc.defs[1].events.size(), 2);
        QCOMPARE(covDesc.removeSampleMean, false);
    }
};

QTEST_GUILESS_MAIN(TestMNEChannelSelection)
#include "test_inv_channel_selection.moc"
