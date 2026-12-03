//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2010-2026 MNE-CPP Authors
 *
 * @file     test_mne_projections.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @brief       Unit tests for the SSP projection items of the dipole fit and their projector.
 */
//=============================================================================================================

#include <QtTest/QtTest>
#include <mne/base/log.h>
#include <QCoreApplication>
#include <QFile>

#include <Eigen/Core>

#include <cmath>
#include <vector>

#include <mne/io/io.h>
#include <mne/core/channel_info.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_types.h>

#include <mne/core/projection.h>
#include <mne/core/named_matrix.h>
#include <mne/inv/dipole_fit/detail/fit_projections.h>
#include <mne/inv/dipole_fit/detail/noise_covariance.h>
#include <mne/io/fiff/fiff_raw_io.h>

using namespace mne;

namespace
{

/** An active projection item over named channels. */
Projection projectionItem(const StringList& cols, const Eigen::MatrixXd& data, int kind = FIFFV_PROJ_ITEM_FIELD, bool active = true)
{
    NamedMatrix vectors(static_cast<int>(data.rows()), static_cast<int>(data.cols()), StringList(), cols, data);
    return Projection(kind, active, "SSP", vectors);
}

/** A channel of a kind. */
ChannelInfo channel(const std::string& name, int kind)
{
    ChannelInfo ch;
    ch.ch_name = name;
    ch.kind = kind;
    return ch;
}

} // namespace

//=============================================================================================================

class TestMneProjections : public QObject
{
    Q_OBJECT

private:
    QString m_sDataPath;
    QString m_sRawFile;

private slots:

    void initTestCase()
    {
        m_sDataPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
        m_sRawFile = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }

    // ── Report of the projection items ──────────────────────────────────────

    void testReportNamesChannelGroups()
    {
        // Like MNE-C, only names starting with MEG / EEG select a channel group; anything else counts as MEG
        const std::vector<Projection> projs = {projectionItem({"MEG 0111", "REF_EEG"}, Eigen::MatrixXd::Ones(1, 2)),
                                               projectionItem({"REF_EEG 1", "REF_EEG 2"}, Eigen::MatrixXd::Ones(1, 2)),
                                               projectionItem({"EEG 001", "EEG 002"}, Eigen::MatrixXd::Ones(1, 2), FIFFV_PROJ_ITEM_FIELD, false)};
        const std::string report = detail::report_projections(projs, "\t");
        QCOMPARE(report, std::string("\t# 1 : SSP : 1 vecs : 2 chs MEG active\n"
                                     "\t# 2 : SSP : 1 vecs : 2 chs MEG active\n"
                                     "\t# 3 : SSP : 1 vecs : 2 chs EEG idle\n"));
        QCOMPARE(detail::report_projections({}, ""), std::string("Empty operator\n"));

        // With the vectors, excluded channels show as zero
        const std::string listed = detail::report_projections({projs[0]}, "", true, {"REF_EEG"});
        QVERIFY(listed.find("MEG 0111") != std::string::npos);
        QVERIFY(listed.find("         1") != std::string::npos);
        QVERIFY(listed.find("         0") != std::string::npos);
    }

    // ── Average EEG reference ───────────────────────────────────────────────

    void testAverageEegReference()
    {
        std::vector<ChannelInfo> chs = {channel("MEG 0111", FIFFV_MEG_CH)};
        QVERIFY(!detail::average_eeg_reference(chs));
        for (int i = 0; i < 5; ++i)
            chs.push_back(channel(QString("EEG%1").arg(i + 1, 3, 10, QChar('0')).toStdString(), FIFFV_EEG_CH));

        const auto avref = detail::average_eeg_reference(chs);
        QVERIFY(avref);
        QCOMPARE(avref->kind, FIFFV_MNE_PROJ_ITEM_EEG_AVREF);
        QVERIFY(avref->active);
        QCOMPARE(avref->data.data.rows(), Eigen::Index{1});
        QCOMPARE(avref->data.col_names.size(), std::size_t{5});
        // MNE-C's single-precision weight
        QCOMPARE(avref->data.data(0, 4), static_cast<double>(static_cast<float>(1.0 / std::sqrt(5.0))));
        QVERIFY(detail::report_projections({*avref}, "").find(" chs EEG active") != std::string::npos);
    }

    // ── Projection items of a dipole fit ────────────────────────────────────

    void testReadFitProjections()
    {
        const std::vector<ChannelInfo> meg = {channel("MEG 0113", FIFFV_MEG_CH)};
        const std::vector<ChannelInfo> eeg = {channel("EEG 001", FIFFV_EEG_CH), channel("EEG 002", FIFFV_EEG_CH)};

        // Without files: nothing for MEG, the average reference for EEG
        auto none = detail::read_fit_projections({}, meg);
        QVERIFY(none && none->empty());
        auto avref = detail::read_fit_projections({}, eeg);
        QVERIFY(avref);
        QCOMPARE(avref->size(), std::size_t{1});
        QCOMPARE((*avref)[0].kind, FIFFV_MNE_PROJ_ITEM_EEG_AVREF);

        QVERIFY(!detail::read_fit_projections({std::filesystem::path(m_sDataPath.toStdU16String()) / "missing-proj.fif"}, meg));

        if (!QFile::exists(m_sRawFile))
            QSKIP("Raw file not found");
        const std::filesystem::path rawPath = m_sRawFile.toStdU16String();
        Raw raw = read_raw_fif(m_sRawFile.toStdString()).value();

        // The file's 3 MEG vectors and its average reference, switched on; no second average reference
        auto projs = detail::read_fit_projections({rawPath}, raw.info.chs);
        QVERIFY(projs);
        QCOMPARE(projs->size(), raw.info.projs.size());
        QVERIFY(std::ranges::all_of(*projs, [](const Projection& p) { return p.active; }));
        Eigen::MatrixXd proj;
        QCOMPARE(Projection::make_projector(*projs, raw.info.ch_names, proj), 4);
        QVERIFY((proj * proj - proj).cwiseAbs().maxCoeff() < 1e-12);

        // Projections that do not affect the channels are omitted
        auto unaffected = detail::read_fit_projections({rawPath}, std::vector<ChannelInfo>{channel("STI 014", FIFFV_STIM_CH)});
        QVERIFY(unaffected && unaffected->empty());
    }

    void testProjOpApplyCov()
    {
        const float invSqrt3 = 1.0f / std::sqrt(3.0f);
        const StringList colNames = {"ch1", "ch2", "ch3"};
        const std::vector<Projection> projs = {projectionItem(colNames, Eigen::MatrixXd::Constant(1, 3, invSqrt3))};
        Eigen::MatrixXd proj;
        QCOMPARE(Projection::make_projector(projs, colNames, proj), 1);

        // A unit diagonal covariance over the same channels
        Covariance cov;
        cov.kind = FIFFV_MNE_NOISE_COV;
        cov.diag = true;
        cov.dim = 3;
        cov.names = colNames;
        cov.data = Eigen::VectorXd::Ones(3);

        // (I - u u^T) I (I - u u^T) with u = (1, 1, 1) / sqrt(3) keeps 2/3 on the diagonal
        QVERIFY(detail::project_noise_cov(cov, proj));
        QVERIFY(cov.diag);
        QVERIFY((cov.data.array() - 2.0 / 3.0).abs().maxCoeff() < 1e-6);

        Covariance other = cov;
        other.dim = 4;
        other.data = Eigen::VectorXd::Ones(4);
        QVERIFY(!detail::project_noise_cov(other, proj));
    }

    void cleanupTestCase()
    {
    }
};

QTEST_GUILESS_MAIN(TestMneProjections)
#include "test_mne_projections.moc"
