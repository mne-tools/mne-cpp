//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_read_raw.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     May 2026
 * @brief    read_raw() and the per-format read_raw_fif/edf/bdf/brainvision functions against MNE-Python.
 *
 * The reference values come from MNE-Python 1.11 on the same files, read with mne.io.read_raw, which gives
 * the same data as mne.io.read_raw_fif, mne.io.read_raw_edf, mne.io.read_raw_bdf and
 * mne.io.read_raw_brainvision:
 *
 *   raw = mne.io.read_raw(path)
 *   raw.ch_names, raw.info["sfreq"], raw.first_samp, raw.last_samp
 *   data = raw.get_data(); data[0, 0], data[1, 10], data[-1, -1]
 *   np.abs(data[0]).sum(), np.abs(data[-1]).sum(); raw.get_data(start=5, stop=15)[2, 3]
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/base/string_utils.h>
#include <mne/core/raw.h>
#include <mne/io/brainvision/brainvision_reader.h>
#include <mne/io/edf/edf_reader.h>
#include <mne/io/fiff/fiff_info_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/raw_reader.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

std::filesystem::path stdpath(const QString& path)
{
    return mne::path_from_utf8(path.toStdString());
}

std::filesystem::path dataPath()
{
    return mne::executable_dir().parent_path() / "resources" / "data" / "mne-cpp-test-data";
}

bool near(double value, double expected, double relTol)
{
    return std::abs(value - expected) <= relTol * std::max(std::abs(expected), 1e-300);
}

/** What MNE-Python reports for one file. */
struct Reference
{
    int nchan;
    double sfreq;
    int firstSamp;
    int lastSamp;
    std::vector<std::string> names; /**< First, second and last channel. */
    double d00;
    double d1_10;
    double dLast;
    double sumAbsFirst;
    double sumAbsLast;
    double seg2_3; /**< get_data(start=5, stop=15)[2, 3]. */
};

/** Compares the raw data of a file with what MNE-Python reports; relTol covers the single-precision samples. */
void compareWithReference(const Raw& raw, const Reference& ref, double relTol)
{
    QCOMPARE(raw.info.nchan, ref.nchan);
    QCOMPARE(static_cast<double>(raw.info.sfreq), ref.sfreq);
    QCOMPARE(raw.first_samp, ref.firstSamp);
    QCOMPARE(raw.last_samp, ref.lastSamp);
    QCOMPARE(raw.info.ch_names.size(), static_cast<std::size_t>(ref.nchan));
    QCOMPARE(raw.info.ch_names[0], ref.names[0]);
    QCOMPARE(raw.info.ch_names[1], ref.names[1]);
    QCOMPARE(raw.info.ch_names.back(), ref.names[2]);

    MatrixXd data;
    MatrixXd times;
    QVERIFY(raw.read_raw_segment(data, times));
    QCOMPARE(data.rows(), Index(ref.nchan));
    QCOMPARE(data.cols(), Index(ref.lastSamp - ref.firstSamp + 1));
    QVERIFY2(near(data(0, 0), ref.d00, relTol), qPrintable(QString::number(data(0, 0), 'g', 17)));
    QVERIFY2(near(data(1, 10), ref.d1_10, relTol), qPrintable(QString::number(data(1, 10), 'g', 17)));
    QVERIFY2(near(data(data.rows() - 1, data.cols() - 1), ref.dLast, relTol), qPrintable(QString::number(data(data.rows() - 1, data.cols() - 1), 'g', 17)));
    QVERIFY2(near(data.row(0).cwiseAbs().sum(), ref.sumAbsFirst, relTol), qPrintable(QString::number(data.row(0).cwiseAbs().sum(), 'g', 17)));
    QVERIFY2(near(data.row(data.rows() - 1).cwiseAbs().sum(), ref.sumAbsLast, relTol), qPrintable(QString::number(data.row(data.rows() - 1).cwiseAbs().sum(), 'g', 17)));
    // Times count from sample 0 of the recording, as raw.first_samp / sfreq does in MNE-Python
    QCOMPARE(times(0, 0), static_cast<double>(static_cast<float>(ref.firstSamp) / raw.info.sfreq));

    MatrixXd segment;
    QVERIFY(raw.read_raw_segment(segment, times, ref.firstSamp + 5, ref.firstSamp + 14));
    QCOMPARE(segment.cols(), Index(10));
    QVERIFY2(near(segment(2, 3), ref.seg2_3, relTol) || (ref.seg2_3 == 0.0 && segment(2, 3) == 0.0), qPrintable(QString::number(segment(2, 3), 'g', 17)));
    QCOMPARE(segment, data.middleCols(5, 10));
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIoReadRaw
 *
 * @brief Tests read_raw() and the per-format readers of mne_io against MNE-Python.
 */
class TestIoReadRaw : public QObject
{
    Q_OBJECT

private slots:
    void testReadRawFif();
    void testReadRawEdf();
    void testReadRawBrainVision();
    void testReadRawBdf();
    void testSelectionAndProjection();
    void testReadInfo();
    void testErrors();

private:
    const std::filesystem::path m_fif = dataPath() / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
    const std::filesystem::path m_edf = dataPath() / "BIDS" / "sub-02" / "ses-01" / "eeg" / "sub-02_ses-01_task-rest_eeg.edf";
    const std::filesystem::path m_vhdr = dataPath() / "BIDS" / "sub-01" / "ses-01" / "ieeg" / "sub-01_ses-01_task-rest_ieeg.vhdr";
};

//=============================================================================================================

void TestIoReadRaw::testReadRawFif()
{
    const Reference ref{376, 300.3074951171875, 12900, 18906, {"MEG 0113", "MEG 0112", "EOG 061"}, -7.8953024303960885e-16, 1.1200741892467184e-15, -4.9854952243568298e-09, 2.0157205258916211e-11, 3.1443857993517898e-05, 9.3388974268799613e-17};
    const Expected<Raw> raw = read_raw(m_fif);
    QVERIFY2(raw.has_value(), raw ? "" : raw.error().what());
    compareWithReference(*raw, ref, 1e-6);

    // read_raw() returns what read_raw_fif() returns
    const Expected<Raw> fif = read_raw_fif(m_fif);
    QVERIFY(fif.has_value());
    MatrixXd a;
    MatrixXd b;
    MatrixXd times;
    QVERIFY(raw->read_raw_segment(a, times, 13000, 13099));
    QVERIFY(fif->read_raw_segment(b, times, 13000, 13099));
    QCOMPARE(a, b);
}

//=============================================================================================================

void TestIoReadRaw::testReadRawEdf()
{
    const Reference ref{25, 128.0, 0, 1227, {"EEG Fp1", "EEG Fp2", "DIG DTRIG"}, 0.17594065629053177, -0.21766657730983444, 0.0, 216.04135336354619, 0.0012000000000000001, 0.17608762516212709};
    const Expected<Raw> raw = read_raw(m_edf);
    QVERIFY2(raw.has_value(), raw ? "" : raw.error().what());
    compareWithReference(*raw, ref, 1e-6);

    // The source reads the samples of the reader, which keeps its file open
    const Expected<Raw> edf = read_raw_edf(m_edf);
    QVERIFY(edf.has_value());
    const auto* source = dynamic_cast<const RawReaderSource*>(edf->source.get());
    QVERIFY(source != nullptr);
    QCOMPARE(source->reader().format_name(), std::string_view("EDF"));
    MatrixXd data;
    MatrixXd times;
    QVERIFY(edf->read_raw_segment(data, times, 100, 199));
    QCOMPARE(data, MatrixXd(source->reader().read_raw_segment(100, 200).cast<double>()));
    QCOMPARE(times(0, 0), 100.0 / 128.0);
}

//=============================================================================================================

void TestIoReadRaw::testReadRawBrainVision()
{
    const Reference ref{32, 1000.0, 0, 7899, {"FP1", "FP2", "ReRef"}, -2.3499999999999999e-05, -1.7499999999999998e-05, 221.5, 0.1894055, 1545295.0, -2.55e-05};
    const Expected<Raw> raw = read_raw(m_vhdr);
    QVERIFY2(raw.has_value(), raw ? "" : raw.error().what());
    compareWithReference(*raw, ref, 1e-6);

    const Expected<Raw> vhdr = read_raw_brainvision(m_vhdr);
    QVERIFY(vhdr.has_value());
    QCOMPARE(dynamic_cast<const RawReaderSource*>(vhdr->source.get())->reader().format_name(), std::string_view("BrainVision"));
}

//=============================================================================================================

void TestIoReadRaw::testReadRawBdf()
{
    // One data record of 4 samples for 3 signals, 24-bit; the Status channel keeps the low 17 bits
    const auto field = [](const QString& s, int width) {
        return s.leftJustified(width, QLatin1Char(' '), true).toLatin1();
    };
    QByteArray bytes = QByteArray("\xff") + field("BIOSEMI", 7) + field("X X X X", 80) + field("Startdate 01-JAN-2026 X X X", 80) + field("01.01.26", 8) + field("12.00.00", 8) + field("1024", 8) + field("24BIT", 44) + field("1", 8) + field("1", 8) + field("3", 4);
    const QList<std::pair<QStringList, int>> columns{{{"EEG Cz", "EXG1", "Status"}, 16}, {QStringList(3), 80}, {{"uV", "mV", "Boolean"}, 8}, {{"-262144", "-262", "-8388608"}, 8}, {{"262143", "262", "8388607"}, 8}, {QStringList(3, "-8388608"), 8}, {QStringList(3, "8388607"), 8}, {QStringList(3), 80}, {QStringList(3, "4"), 8}, {QStringList(3), 32}};
    for (const auto& [column, width] : columns) {
        for (const QString& value : column) {
            bytes += field(value, width);
        }
    }
    QCOMPARE(bytes.size(), 1024);
    for (const qint32 value : {-8388608, -1000, 0, 8388607, 100, -200, 300, -400, 0, -65531, 65539, 8388607}) {
        bytes.append(char(value & 0xff)).append(char((value >> 8) & 0xff)).append(char((value >> 16) & 0xff));
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile bdf(dir.filePath(QStringLiteral("synth.bdf")));
    QVERIFY(bdf.open(QIODevice::WriteOnly));
    bdf.write(bytes);
    bdf.close();

    // mne.io.read_raw_bdf(synth.bdf).get_data() (mne 1.11) on the same bytes
    MatrixXd expected(3, 4);
    expected << -0.262144, -3.1734317286867926e-05, -4.843750288709998e-07, 0.262143,
        3.1388999902333236e-06, -6.2309507269447055e-06, 9.385467135018676e-06, -1.2477517871730058e-05,
        0.0, 65541.0, 65539.0, 131071.0;
    const Expected<Raw> raw = read_raw(stdpath(bdf.fileName()));
    QVERIFY2(raw.has_value(), raw ? "" : raw.error().what());
    QCOMPARE(raw->info.nchan, 3);
    QCOMPARE(raw->last_samp, 3);
    MatrixXd data;
    MatrixXd times;
    QVERIFY(raw->read_raw_segment(data, times));
    for (int k = 0; k < 3; ++k) {
        QVERIFY2((data.row(k) - expected.row(k)).cwiseAbs().maxCoeff() < 1e-6 * expected.row(k).cwiseAbs().maxCoeff(), qPrintable(QString::number(k)));
    }
    QVERIFY(read_raw_bdf(stdpath(bdf.fileName())).has_value());
    // As in MNE-Python, read_raw_edf reads only .edf and read_raw_bdf only .bdf
    QCOMPARE(read_raw_edf(stdpath(bdf.fileName())).error().code, ErrorCode::Format);
    QCOMPARE(read_raw_bdf(m_edf).error().code, ErrorCode::Format);
}

//=============================================================================================================

void TestIoReadRaw::testSelectionAndProjection()
{
    Expected<Raw> raw = read_raw(m_edf);
    QVERIFY(raw.has_value());
    MatrixXd all;
    MatrixXd times;
    SparseMatrix<double> mult;
    QVERIFY(raw->read_raw_segment(all, times, mult, 10, 59));
    QCOMPARE(mult.rows(), Index(25));
    QCOMPARE(MatrixXd(mult), MatrixXd(MatrixXd::Identity(25, 25)));

    RowVectorXi sel(2);
    sel << 3, 0;
    MatrixXd picked;
    QVERIFY(raw->read_raw_segment(picked, times, 10, 59, sel));
    QCOMPARE(picked.row(0), all.row(3));
    QCOMPARE(picked.row(1), all.row(0));

    // A projector applies to the physical samples; the calibrations are not applied twice
    const Index n = raw->info.nchan;
    raw->proj = MatrixXd::Identity(n, n) - MatrixXd::Constant(n, n, 1.0 / static_cast<double>(n));
    MatrixXd projected;
    QVERIFY(raw->read_raw_segment(projected, times, mult, 10, 59));
    QVERIFY((projected - raw->proj * all).cwiseAbs().maxCoeff() < 1e-12);
    QVERIFY((MatrixXd(mult) - raw->proj).cwiseAbs().maxCoeff() < 1e-15);
    QVERIFY(raw->read_raw_segment(picked, times, 10, 59, sel));
    QVERIFY((picked.row(0) - projected.row(3)).cwiseAbs().maxCoeff() < 1e-12);

    // Out of range: clamped to the data, empty ranges and unknown channels fail
    QVERIFY(raw->read_raw_segment(projected, times, 1200, 5000));
    QCOMPARE(projected.cols(), Index(28));
    QVERIFY(!raw->read_raw_segment(projected, times, 2000, 3000));
    RowVectorXi bad(1);
    bad << 25;
    QVERIFY(!raw->read_raw_segment(projected, times, 0, 10, bad));
}

//=============================================================================================================

void TestIoReadRaw::testReadInfo()
{
    const Expected<Info> info = read_info(m_fif);
    QVERIFY2(info.has_value(), info ? "" : info.error().what());
    const Expected<Raw> raw = read_raw_fif(m_fif);
    QVERIFY(raw.has_value());
    // mne.io.read_info: 376 channels at 300.3074951171875 Hz, bads ['MEG 2443', 'EEG 053'], 4 projectors,
    // highpass 0.1 Hz, lowpass 80 Hz, meas_date 1038942070.7201 s
    QCOMPARE(info->nchan, 376);
    QCOMPARE(static_cast<double>(info->sfreq), 300.3074951171875);
    QCOMPARE(info->bads, (std::vector<std::string>{"MEG 2443", "EEG 053"}));
    QCOMPARE(info->projs.size(), std::size_t{4});
    QCOMPARE(info->highpass, 0.1f);
    QCOMPARE(info->lowpass, 80.0f);
    QCOMPARE(info->meas_date[0], 1038942070);
    QCOMPARE(info->meas_date[1], 720100);
    QCOMPARE(info->ch_names, raw->info.ch_names);
    QCOMPARE(info->sfreq, raw->info.sfreq);
    QCOMPARE(info->bads, raw->info.bads);
    QCOMPARE(info->projs.size(), raw->info.projs.size());

    QCOMPARE(read_info(dataPath() / "missing.fif").error().code, ErrorCode::Io);
    QCOMPARE(read_info(m_edf).error().code, ErrorCode::Format);
}

//=============================================================================================================

void TestIoReadRaw::testErrors()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path root = stdpath(dir.path());

    // Unsupported extensions, as mne.io.read_raw raises for them
    QCOMPARE(read_raw(root / "data.txt").error().code, ErrorCode::Format);
    QCOMPARE(read_raw(root / "data").error().code, ErrorCode::Format);
    // Missing files of every format
    QCOMPARE(read_raw(root / "missing.fif").error().code, ErrorCode::Io);
    QCOMPARE(read_raw(root / "missing.edf").error().code, ErrorCode::Io);
    QCOMPARE(read_raw(root / "missing.bdf").error().code, ErrorCode::Io);
    QCOMPARE(read_raw(root / "missing.vhdr").error().code, ErrorCode::Io);
    // A header that does not parse, and a file with the wrong reader
    QFile garbage(dir.filePath(QStringLiteral("garbage.vhdr")));
    QVERIFY(garbage.open(QIODevice::WriteOnly));
    garbage.write("not a BrainVision header\n");
    garbage.close();
    QCOMPARE(read_raw(stdpath(garbage.fileName())).error().code, ErrorCode::Format);
    QCOMPARE(read_raw_brainvision(m_edf).error().code, ErrorCode::Format);
    QCOMPARE(read_raw_edf(m_vhdr).error().code, ErrorCode::Format);
    // Extensions in any letter case
    const QString upper = dir.filePath(QStringLiteral("COPY.EDF"));
    QVERIFY(QFile::copy(QString::fromStdString(mne::utf8_from_path(m_edf)), upper));
    const Expected<Raw> raw = read_raw(stdpath(upper));
    QVERIFY(raw.has_value());
    QCOMPARE(raw->info.nchan, 25);
    // open_raw needs a reader
    QCOMPARE(open_raw(nullptr, m_edf).error().code, ErrorCode::Io);
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestIoReadRaw)
#include "test_io_read_raw.moc"
