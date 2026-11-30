//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    FIFF library: fixed-length epochs, CTF compensation, the file directory and raw buffers, and handing
 *           recordings to another application.
 *
 * Compares every value with MNE-Python 1.11 (make_fixed_length_epochs, make_compensator, fiff_open,
 * read_raw_fif) on the sample recording and a CTF test file. Exits non-zero on any mismatch. With
 * MNE_CPP_FIGURE_DIR set, the epochs with their average and a CTF channel before and after compensation are
 * written as figures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/compensation.h>
#include <mne/io/fiff/fiff_data_ref.h>
#include <mne/io/fiff/fiff_dir_entry.h>
#include <mne/core/epochs.h>
#include <mne/io/fiff/fiff_file_sharer.h>
#include <mne/io/fiff/fiff_id.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_raw_dir.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_time.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdlib>
#include <format>
#include <limits>
#include <print>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    QCommandLineOption dataOption("data", "MNE-CPP test data <dir>.", "dir",
                                  QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data");
    QCommandLineOption ctfOption("ctf", "CTF raw file with compensation matrices.", "file", QString(MNE_CTF_FILE));
    parser.addOption(dataOption);
    parser.addOption(ctfOption);
    parser.process(app);
    const QString rawPath = parser.value(dataOption) + "/MEG/sample/sample_audvis_trunc_raw.fif";
    QTemporaryDir tmp;
    bool ok = tmp.isValid();

    //! [fiff_epochs_usage]
    Raw raw = read_raw_fif(rawPath.toStdString()).value();
    MatrixXd data;
    MatrixXd times;
    ok &= raw.read_raw_segment(data, times); // all 6007 samples
    const double sfreq = raw.info.sfreq;
    const std::vector<EpochData> epochs = Epochs::makeFixedLengthEpochs(data, sfreq, 2.0, 0.5); // 2 s, 0.5 s overlap
    const Evoked average = Epochs::averageEpochs(epochs, sfreq);
    //! [fiff_epochs_usage]
    // mne.make_fixed_length_epochs(raw, duration=2, overlap=0.5): 13 epochs of 601 samples, 450 samples apart
    ok &= expect(epochs.size() == 13 && epochs[0].data.cols() == 601 && std::lround((epochs[1].tmin - epochs[0].tmin) * sfreq) == 450 && average.nave == 13,
                 "Epochs/EpochData: 13 fixed-length epochs like mne.make_fixed_length_epochs, averaged over 13");

    //! [fiff_raw_dir_usage]
    // The raw data directory: one FiffRawDir per data buffer, each pointing at its FiffDirEntry in the file.
    const std::vector<FiffRawDir>& rawdir = fiff_raw_source(raw)->rawdir;
    int samples = 0;
    for (const FiffRawDir& buffer : rawdir)
        samples += buffer.nsamp;
    const FiffDirEntry firstBuffer = rawdir.front().ent;
    //! [fiff_raw_dir_usage]
    // mne.io.read_raw_fif: 2 buffers, 6007 samples from first_samp 12900; fiff_open lists 640 directory entries
    ok &= expect(rawdir.size() == 2 && samples == 6007 && rawdir.front().first == 12900 && firstBuffer.kind == FIFF_DATA_BUFFER,
                 "FiffRawDir/FiffDirEntry: 2 data buffers cover the 6007 samples from sample 12900");

    //! [fiff_dir_entry_usage]
    FiffStream stream(rawPath.toStdU16String());
    ok &= stream.open();
    const std::vector<FiffDirEntry>& directory = stream.dir(); // every tag (kind, type, size, position) + a kind -1 end
    const FiffTime created = stream.id().time;                 // seconds and microseconds since 1970
    stream.close();
    //! [fiff_dir_entry_usage]
    // mne fiff_open: 640 entries; file_id secs 1411146352, usecs 0
    ok &= expect(directory.size() == 641 && directory.back().kind == -1 && created.secs == 1411146352 && created.usecs == 0 && FiffTime::storage_size() == 8 && FiffDirEntry::storage_size() == 16,
                 "FiffDirEntry/FiffTime: the 640 tags of mne fiff_open plus the end entry; the file id was written at 1411146352 s");

    //! [fiff_data_ref_usage]
    // A reference to data in an external file: 2 x 32-bit type and byte order, 2 x 64-bit size and offset.
    FiffDataRef reference;
    reference.size = 3LL << 31; // beyond 2 GiB
    reference.offset = 1024;
    //! [fiff_data_ref_usage]
    ok &= expect(FiffDataRef::storage_size() == 24 && reference.size > std::numeric_limits<qint32>::max(), "FiffDataRef: 24-byte record with 64-bit size and offset");

    //! [fiff_ctf_comp_usage]
    // CTF third-order gradient compensation: info.comps holds one Compensation per grade.
    const Raw ctf = read_raw_fif(parser.value(ctfOption).toStdString()).value();
    Compensation toGrade1;
    ok &= ctf.info.make_compensator(0, 1, toGrade1); // uncompensated -> grade 1
    //! [fiff_ctf_comp_usage]
    // mne._fiff.compensator.make_compensator(info, 0, 1) on ctf_grade0_raw.fif: 36 x 36, ||C - I||_F = 0.1947596520139745
    const MatrixXd& compensator = toGrade1.data.data;
    ok &= expect(ctf.info.comps.size() == 5 && compensator.rows() == 36 && std::abs((compensator - MatrixXd::Identity(36, 36)).norm() - 0.1947596520139745) < 1e-6,
                 "Compensation: 5 compensation grades; the grade-1 compensator matches mne make_compensator");

    //! [fiff_file_sharer_usage]
    // Hand a finished recording to another application through a shared directory.
    const std::filesystem::path shared = std::filesystem::path(tmp.path().toStdU16String()) / "shared";
    FiffFileSharer consumer(shared);
    consumer.clear();
    FiffFileSharer producer(shared);
    producer.copy_realtime_file(rawPath.toStdU16String()).value();           // shared/realtime_file0_raw.fif
    const std::vector<std::filesystem::path> arrived = consumer.new_files(); // call it when a watcher reports a change
    //! [fiff_file_sharer_usage]
    const Raw sharedRaw = read_raw_fif(arrived.empty() ? shared : arrived.front()).value();
    ok &= expect(arrived.size() == 1 && sharedRaw.last_samp - sharedRaw.first_samp + 1 == 6007,
                 "FiffFileSharer: the consumer gets the shared recording and it reads back with all 6007 samples");

    //! [fiff_structure_figure]
    // The epochs of the first channel and their average, and the first CTF channel before and after compensation
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    const Eigen::Index channel = 0;
    const double toFtPerCm = 1e13; // T/m -> fT/cm
    viz::LineChart epochChart;
    for (const EpochData& epoch : epochs) {
        std::vector<double> t(static_cast<std::size_t>(epoch.data.cols()));
        std::vector<double> y(t.size());
        for (std::size_t i = 0; i < t.size(); ++i) {
            t[i] = static_cast<double>(i) / sfreq;
            y[i] = epoch.data(channel, static_cast<Eigen::Index>(i)) * toFtPerCm;
        }
        epochChart.add_series(t, y, &epoch == &epochs.front() ? std::format("{} epochs", epochs.size()) : std::string(), viz::Color{190, 190, 190});
    }
    std::vector<double> averageY(static_cast<std::size_t>(average.data.cols()));
    for (std::size_t i = 0; i < averageY.size(); ++i) {
        averageY[i] = average.data(channel, static_cast<Eigen::Index>(i)) * toFtPerCm;
    }
    epochChart.add_series(epochChart.series().front().x, averageY, "average", viz::Color{20, 90, 180});
    epochChart.set_title(std::format("{}: fixed-length epochs of 2 s and their average", raw.info.ch_names.front()));
    epochChart.set_x_label("time in epoch (s)");
    epochChart.set_y_label("fT/cm");
    viz::FigureWriter::save(epochChart.render(880, 480, metrics, font), "fixed_length_epochs",
                            std::format("The {} fixed-length 2 s epochs of {} (grey) and their average (blue): the epochs are not time-locked "
                                        "to events, so most of their activity averages out.",
                                        epochs.size(), raw.info.ch_names.front()));

    MatrixXd ctfData;
    MatrixXd ctfTimes;
    if (ctf.read_raw_segment(ctfData, ctfTimes) && compensator.cols() == ctfData.rows()) {
        const MatrixXd compensated = compensator * ctfData;
        std::vector<double> t(static_cast<std::size_t>(ctfData.cols()));
        std::vector<double> before(t.size());
        std::vector<double> after(t.size());
        for (std::size_t i = 0; i < t.size(); ++i) {
            t[i] = 1000.0 * ctfTimes(0, static_cast<Eigen::Index>(i));
            before[i] = 1e12 * ctfData(channel, static_cast<Eigen::Index>(i)); // T -> pT
            after[i] = 1e12 * compensated(channel, static_cast<Eigen::Index>(i));
        }
        viz::LineChart ctfChart;
        ctfChart.add_series(t, before, "uncompensated (grade 0)", viz::Color{120, 120, 120});
        ctfChart.add_series(t, after, "compensated (grade 1)", viz::Color{200, 60, 20});
        ctfChart.set_title(std::format("{}: first-order gradient compensation", ctf.info.ch_names.front()));
        ctfChart.set_x_label("time (ms)");
        ctfChart.set_y_label("pT");
        viz::FigureWriter::save(ctfChart.render(880, 480, metrics, font), "ctf_compensation",
                                std::format("CTF channel {} before and after the grade-1 compensator, which subtracts weighted "
                                            "reference channels from every MEG channel.",
                                            ctf.info.ch_names.front()));
    }
    //! [fiff_structure_figure]

    std::println("{}", ok ? "All fiff structure checks passed." : "fiff structure checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
