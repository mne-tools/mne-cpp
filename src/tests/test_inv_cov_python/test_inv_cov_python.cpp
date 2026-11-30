//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_cov_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Cross validates InvCovMatrix reading, projection, regularisation and whitening against mne-python.
 *
 * InvCovMatrix is the noise model of the dipole fit and the MNE-C style
 * inverse code; whatever it gets wrong shows up in the whitened data. The
 * expected values are squared norms of whitened data, x^T C^+ x, from
 * mne-python / numpy on the same files:
 *
 *   ev = read_evokeds('sample_audvis-ave.fif', 0, proj=False).pick('meg', exclude='bads')
 *   P  = make_projector(ev.info['projs'], ev.ch_names)[0]
 *   x  = P @ ev.data[:, 200]
 *   C  = P @ cov[ev.ch_names] @ P.T
 *   x @ pinv(C, rcond=1e-10) @ x                                    # rank 302
 *   C[t, t] += reg * mean(diag(C)[t]) for t in (mag, grad); x @ solve(C, x)
 *   sum(x ** 2 / diag(C))                                           # diagonal only
 *   sum(y ** 2 / diag(adhoc)), y = ev.data[:, 200]                  # grad 5e-13, mag 20e-15
 *
 * The precomputed-eigen and diagonal files are written by Covariance and read
 * back through InvCovMatrix::read, so the reader's handling of
 * FIFF_MNE_COV_EIGENVALUES/EIGENVECTORS and FIFF_MNE_COV_DIAG is exercised too.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/inv_cov_matrix.h>
#include <mne/base/string_utils.h>
#include <mne/inv/inv_proj_op.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/evoked.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_file.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QFile>
#include <QTemporaryDir>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <functional>
#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

constexpr double kMahalanobisPinv = 1462.0502702959539;
constexpr double kMahalanobisReg010 = 756.3966212888006;
constexpr double kMahalanobisReg005 = 930.9044770727442;
constexpr double kMahalanobisDiagonalOnly = 639.001463278667;
constexpr double kMahalanobisAdHoc = 36555.704660402494;

} // namespace

//=============================================================================================================
/**
 * Cross validates InvCovMatrix against mne-python.
 */
class TestMneCovPython : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void readsHeader();
    void whitensProjected_data();
    void whitensProjected();
    void readsPrecomputedEigen();
    void readsDiagonal();
    void rejectsBadInput();

private:
    std::unique_ptr<InvCovMatrix> projectedNoise() const;
    double whitenedNorm2(const InvCovMatrix& cov, const VectorXf& data) const;

    QString m_covPath;
    QTemporaryDir m_dir;
    Evoked m_evoked;
    StringList m_names;
    VectorXf m_raw;
    VectorXf m_projected;
    std::unique_ptr<InvProjOp> m_proj;
};

//=============================================================================================================

void TestMneCovPython::initTestCase()
{
    const QString base = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample";
    m_covPath = base + "/sample_audvis-cov.fif";
    QFile aveFile(base + "/sample_audvis-ave.fif");
    QVERIFY2(QFile::exists(m_covPath) && aveFile.exists(), "test data missing");
    QVERIFY(m_dir.isValid());

    Evoked evoked = read_evoked((base + "/sample_audvis-ave.fif").toStdU16String(), 0, {}, false).value();
    for (const std::string& name : evoked.info.ch_names) {
        if (name.starts_with("MEG") && !std::ranges::contains(evoked.info.bads, name))
            m_names.push_back(name);
    }
    QCOMPARE(m_names.size(), 305);
    m_evoked = evoked.pick_channels(m_names);
    QVERIFY(std::abs(m_evoked.times[200] - 0.1331968087722586) < 1e-6);
    m_raw = m_evoked.data.col(200).cast<float>();

    auto made = InvProjOp::make_projection({aveFile.fileName().toStdU16String()}, std::span(m_evoked.info.chs).first(m_names.size()));
    QVERIFY(made && *made);
    m_proj = std::move(*made);
    QVERIFY(m_proj);
    m_proj->assign_channels(m_names);
    QVERIFY(m_proj->make_proj());
    QCOMPARE(m_proj->nvec, 3);
    m_projected = m_raw;
    QVERIFY(m_proj->project_vector(m_projected, true));
    QVERIFY(std::abs(m_projected.cast<double>().norm() - 8.34902414341237e-11) < 1e-6 * 8.34902414341237e-11);
}

//=============================================================================================================

std::unique_ptr<InvCovMatrix> TestMneCovPython::projectedNoise() const
{
    auto cov = InvCovMatrix::read(m_covPath.toStdU16String(), FIFFV_MNE_NOISE_COV);
    if (!cov)
        return nullptr;
    auto picked = cov->pick_chs_omit(m_names, false, m_evoked.info.chs);
    if (!picked || !m_proj->apply_cov(*picked) || picked->classify_channels(m_evoked.info.chs, static_cast<int>(m_names.size())) != 0)
        return nullptr;
    return picked;
}

double TestMneCovPython::whitenedNorm2(const InvCovMatrix& cov, const VectorXf& data) const
{
    VectorXf in = data;
    VectorXf out(data.size());
    if (cov.whiten_vector(in, out, static_cast<int>(data.size())) != 0)
        return -1.0;
    return out.cast<double>().squaredNorm();
}

//=============================================================================================================

void TestMneCovPython::readsHeader()
{
    auto cov = InvCovMatrix::read(m_covPath.toStdU16String(), FIFFV_MNE_NOISE_COV);
    QVERIFY(cov);
    QCOMPARE(cov->ncov, 366);
    QCOMPARE(cov->nfree, 15972);
    // Name lists are read without spaces (see test_core_covariance_python).
    QCOMPARE(cov->bads, StringList({"MEG 2443", "EEG 053"}));
    QVERIFY(!cov->is_diag());
    QVERIFY(cov->proj);
    QCOMPARE(cov->proj->items.size(), std::size_t{4});

    // np.tril(cov.data).sum(): the packed lower triangle.
    QVERIFY(std::abs(cov->cov.sum() - 5.77960081287843e-10) < 1e-9 * 5.77960081287843e-10);
    double trace = 0.0;
    for (int k = 0; k < cov->ncov; ++k)
        trace += cov->cov[InvCovMatrix::lt_packed_index(k, k)];
    QVERIFY(std::abs(trace - 1.1556972519969712e-09) < 1e-9 * 1.1556972519969712e-09);
}

//=============================================================================================================

void TestMneCovPython::whitensProjected_data()
{
    QTest::addColumn<QString>("mode");
    QTest::addColumn<double>("reg");
    QTest::addColumn<double>("expected");

    QTest::newRow("full rank 302") << "eigen" << 0.0 << kMahalanobisPinv;
    QTest::newRow("regularised 0.1") << "eigen" << 0.1 << kMahalanobisReg010;
    QTest::newRow("regularised 0.05") << "eigen" << 0.05 << kMahalanobisReg005;
    QTest::newRow("diagonal only") << "diag" << 0.0 << kMahalanobisDiagonalOnly;
}

void TestMneCovPython::whitensProjected()
{
    QFETCH(QString, mode);
    QFETCH(double, reg);
    QFETCH(double, expected);

    auto cov = projectedNoise();
    QVERIFY(cov);
    if (reg > 0.0)
        cov->regularize(Vector3f(static_cast<float>(reg), static_cast<float>(reg), 0.0f));
    if (mode == "diag")
        cov->revert_to_diag();
    QCOMPARE(cov->decompose_eigen(), 0);
    if (mode == "eigen" && reg == 0.0)
        QCOMPARE(cov->nzero, 3);

    const double norm2 = whitenedNorm2(*cov, m_projected);
    QVERIFY2(std::abs(norm2 - expected) < 1e-4 * expected,
             qPrintable(QStringLiteral("x^T C^+ x = %1, mne-python %2").arg(norm2, 0, 'g', 12).arg(expected, 0, 'g', 12)));
}

//=============================================================================================================

void TestMneCovPython::readsPrecomputedEigen()
{
    Covariance cov = read_cov(m_covPath.toStdString()).value();
    Covariance prepared = cov.pick_channels(m_names).prepare_noise_cov(m_evoked.info, m_names);
    QCOMPARE(static_cast<int>(prepared.eig.size()), 305);
    prepared.projs.clear();
    prepared.bads.clear();
    const QString path = m_dir.filePath("eig-cov.fif");
    QVERIFY(write_cov(path.toStdString(), prepared));

    auto read = InvCovMatrix::read(path.toStdU16String(), prepared.kind);
    QVERIFY(read);
    QCOMPARE(static_cast<int>(read->lambda.size()), 305);
    QCOMPARE(static_cast<int>(read->eigen.rows()), 305);
    QCOMPARE(read->nzero, 3);
    QCOMPARE(read->decompose_eigen(), 0);

    const double norm2 = whitenedNorm2(*read, m_projected);
    QVERIFY2(std::abs(norm2 - kMahalanobisPinv) < 1e-4 * kMahalanobisPinv,
             qPrintable(QStringLiteral("x^T C^+ x = %1").arg(norm2, 0, 'g', 12)));

    // The three null-space components drop out, so unprojected data whitens the same.
    const double rawNorm2 = whitenedNorm2(*read, m_raw);
    QVERIFY2(std::abs(rawNorm2 - 1462.0502794767388) < 1e-4 * 1462.0502794767388,
             qPrintable(QStringLiteral("unprojected x^T C^+ x = %1").arg(rawNorm2, 0, 'g', 12)));
}

//=============================================================================================================

void TestMneCovPython::readsDiagonal()
{
    Covariance adHoc;
    adHoc.kind = FIFFV_MNE_NOISE_COV;
    adHoc.diag = true;
    adHoc.dim = static_cast<int>(m_names.size());
    adHoc.names = m_names;
    adHoc.nfree = 1;
    adHoc.data.resize(adHoc.dim, 1);
    for (int k = 0; k < adHoc.dim; ++k) {
        const double sd = m_evoked.info.chs[k].unit == FIFF_UNIT_T ? 20e-15 : 5e-13;
        adHoc.data(k, 0) = sd * sd;
    }
    const QString path = m_dir.filePath("diag-cov.fif");
    QVERIFY(write_cov(path.toStdString(), adHoc));

    auto read = InvCovMatrix::read(path.toStdU16String(), FIFFV_MNE_NOISE_COV);
    QVERIFY(read);
    QVERIFY(read->is_diag());
    QCOMPARE(read->ncov, 305);
    QCOMPARE(read->decompose_eigen(), 0);

    const double norm2 = whitenedNorm2(*read, m_raw);
    QVERIFY2(std::abs(norm2 - kMahalanobisAdHoc) < 1e-4 * kMahalanobisAdHoc,
             qPrintable(QStringLiteral("x^T C^-1 x = %1").arg(norm2, 0, 'g', 12)));

    auto dup = read->dup();
    QVERIFY(dup->is_diag());
    QCOMPARE(dup->decompose_eigen(), 0);
    QVERIFY(std::abs(whitenedNorm2(*dup, m_raw) - norm2) < 1e-9 * norm2);
}

//=============================================================================================================

void TestMneCovPython::rejectsBadInput()
{
    auto cov = InvCovMatrix::read(m_covPath.toStdU16String(), FIFFV_MNE_NOISE_COV);
    QVERIFY(cov);
    QVERIFY(!cov->pick_chs_omit(StringList{"NOT A CHANNEL"}, false));
    QVERIFY(!cov->pick_chs_omit(StringList{}, false));
    // The channel infos describe the picked names one by one; fewer of them are refused, not overrun
    const StringList two{m_names[0], m_names[1]};
    QVERIFY(!cov->pick_chs_omit(two, true, std::span(m_evoked.info.chs).first(1)));
    const auto picked = cov->pick_chs_omit(two, true, std::span(m_evoked.info.chs).first(2));
    QVERIFY(picked);
    QCOMPARE(picked->names, two);

    VectorXf data = VectorXf::Zero(10);
    VectorXf out(10);
    QVERIFY(cov->whiten_vector(data, out, 10) != 0);
    QVERIFY(cov->add_inv() != 0);
    QVERIFY(cov->condition(1e-6f, -1) != 0);

    QVERIFY(!InvCovMatrix::read(m_covPath.toStdU16String(), 99));
    QVERIFY(!InvCovMatrix::read(m_dir.filePath("missing-cov.fif").toStdU16String(), FIFFV_MNE_NOISE_COV));

    // Hand-written covariance blocks, read as MNE-C mne_read_cov does: float data is accepted, all-zero
    // double data, a data tag of another type, missing data, a wrong name count or eigenvalues without
    // eigenvectors are not
    const auto covFile = [this](const QString& name, const std::function<void(FiffStream&)>& body, bool block = true) -> std::filesystem::path {
        QFile file(m_dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly))
            return {};
        auto stream = FiffStream::start_file(m_dir.filePath(name).toStdU16String());
        if (block)
            stream->start_block(FIFFB_MNE_COV);
        const fiff_int_t kind = FIFFV_MNE_NOISE_COV;
        stream->write_int(FIFF_MNE_COV_KIND, &kind);
        body(*stream);
        if (block)
            stream->end_block(FIFFB_MNE_COV);
        stream->end_file();
        return file.fileName().toStdU16String();
    };
    const fiff_int_t three = 3;
    const float floats[6] = {1.0f, 0.0f, 2.0f, 0.0f, 0.0f, 3.0f};
    const double zeros[6] = {};
    const fiff_int_t ints[6] = {1, 0, 2, 0, 0, 3};
    const auto dim = [&](FiffStream& s) {
        s.write_int(FIFF_MNE_COV_DIM, &three);
    };
    QVERIFY(!InvCovMatrix::read(covFile("nocov.fif", dim, false), FIFFV_MNE_NOISE_COV));
    QVERIFY(!InvCovMatrix::read(covFile("nodim.fif", [](FiffStream&) {}), FIFFV_MNE_NOISE_COV));
    QVERIFY(!InvCovMatrix::read(covFile("nodata.fif", dim), FIFFV_MNE_NOISE_COV));
    QVERIFY(!InvCovMatrix::read(covFile("names.fif", [&](FiffStream& s) {
                                    dim(s);
                                    s.write_name_list(FIFF_MNE_ROW_NAMES, {"A", "B"});
                                }),
                                FIFFV_MNE_NOISE_COV));
    for (const fiff_int_t tag : {FIFF_MNE_COV_DIAG, FIFF_MNE_COV}) {
        auto floatCov = InvCovMatrix::read(covFile("float.fif", [&](FiffStream& s) {
                                               dim(s);
                                               s.write_float(tag, floats, tag == FIFF_MNE_COV ? 6 : 3);
                                           }),
                                           FIFFV_MNE_NOISE_COV);
        QVERIFY(floatCov);
        QCOMPARE(bool(floatCov->is_diag()), tag == FIFF_MNE_COV_DIAG);
        QCOMPARE(floatCov->ncov, 3);
        QVERIFY(!InvCovMatrix::read(covFile("zero.fif", [&](FiffStream& s) {
                                        dim(s);
                                        s.write_double(tag, zeros, tag == FIFF_MNE_COV ? 6 : 3);
                                    }),
                                    FIFFV_MNE_NOISE_COV));
        if (tag == FIFF_MNE_COV_DIAG) {
            QVERIFY(!InvCovMatrix::read(covFile("int.fif", [&](FiffStream& s) {
                                            dim(s);
                                            s.write_int(tag, ints, 3);
                                        }),
                                        FIFFV_MNE_NOISE_COV));
        }
    }
    // An EEG, a magnetometer and an unclassified channel; a user-selected rank of one keeps the largest component
    auto named = InvCovMatrix::read(covFile("named.fif", [&](FiffStream& s) {
                                        dim(s);
                                        s.write_name_list(FIFF_MNE_ROW_NAMES, {"E", "M", "X"});
                                        s.write_float(FIFF_MNE_COV, floats, 6);
                                    }),
                                    FIFFV_MNE_NOISE_COV);
    QVERIFY(named);
    QVERIFY(named->classify_channels({}, 0) != 0);
    std::vector<ChannelInfo> chs(3);
    chs[0].ch_name = "E";
    chs[0].kind = FIFFV_EEG_CH;
    chs[1].ch_name = "M";
    chs[1].kind = FIFFV_MEG_CH;
    chs[1].unit = FIFF_UNIT_T;
    chs[2].ch_name = "X";
    chs[2].kind = FIFFV_MISC_CH;
    QCOMPARE(named->classify_channels(chs, 3), 0);
    QCOMPARE(named->decompose_eigen_small(-1.0f, 1), 0);
    QCOMPARE(named->nzero, 2);

    const double lambda[3] = {0.0, 1.0, 2.0};
    QVERIFY(!InvCovMatrix::read(covFile("noeigvec.fif", [&](FiffStream& s) {
                                    dim(s);
                                    s.write_float(FIFF_MNE_COV, floats, 6);
                                    s.write_double(FIFF_MNE_COV_EIGENVALUES, lambda, 3);
                                }),
                                FIFFV_MNE_NOISE_COV));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneCovPython)
#include "test_inv_cov_python.moc"

#include <vector>
