//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_blochsim.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests blochsim:// and MRReadoutDecoder: physics parity with ex_mri_closed_loop, segment headers, feedback timing, controls.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acquisition_device.h>
#include <mne/acq/devices/device_schemes.h>
#include <mne/acq/mr_readout.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_reader.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstring>
#include <numbers>
#include <optional>
#include <random>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

constexpr std::size_t kMatrix = 24;
constexpr std::size_t kPixels = kMatrix * kMatrix;

/** What the ex_mri_closed_loop client saw of one scan. */
struct Scan
{
    std::array<double, kMatrix> peak{};
    std::vector<std::complex<double>> kspace = std::vector<std::complex<double>>(kPixels);
    std::vector<double> sequence; // kMatrix samples of the "sequence" stream, 8 channels each
    std::vector<MRReadoutHeader> headers;
    std::vector<SegmentHeader> segments;
    bool completed = false;
};

/** Writes one sample of @p values at the earliest sample the device still takes. */
bool write_feedback(StreamWriter& writer, const std::vector<double>& values)
{
    const std::uint64_t at = std::max(writer.writePosition(), writer.earliestWritableSample());
    auto view = writer.beginWriteAt(at, 1, 1s);
    if (!view) {
        return false;
    }
    for (std::size_t c = 0; c < values.size(); ++c) {
        std::memcpy(view->part(0).at(c, 0), &values[c], sizeof(double));
    }
    writer.commit(1);
    return true;
}

/** Reads @p count Float64 samples of @p channels channels, sample after sample. */
std::vector<double> read_doubles(StreamReader& reader, std::size_t count, std::size_t channels)
{
    std::vector<double> out;
    out.reserve(count * channels);
    while (out.size() < count * channels) {
        auto view = reader.acquire(1, 10s, count - out.size() / channels);
        if (!view) {
            return out;
        }
        for (std::size_t p = 0; p < view->partCount(); ++p) {
            for (std::size_t s = 0; s < view->part(p).samples; ++s) {
                for (std::size_t c = 0; c < channels; ++c) {
                    double value = 0.0;
                    std::memcpy(&value, view->part(p).at(c, s), sizeof(double));
                    out.push_back(value);
                }
            }
        }
        static_cast<void>(reader.release(*view));
    }
    return out;
}

/**
 * One 24-TR scan as ex_mri_closed_loop runs it, in lockstep: after each line the client sends the tracker's pose
 * (closed loop) and, from TR 16 on, the boosted flip angle (EEG trigger) for the next TR.
 */
Scan run_scan(bool head_moves, bool eeg_trigger, bool correct_motion)
{
    Scan scan;
    std::string uri = "blochsim://?matrix=24&pacing=lockstep&frames=1&noise=0.1&seed=20261205";
    if (head_moves) {
        uri += "&motion=7:15";
    }
    auto device = AcquisitionDevice::open(uri);
    if (!device) {
        qWarning() << device.error().text().c_str();
        return scan;
    }
    auto kspace = device->findStream("kspace").reader(StreamReader::ReadMode::Lossless);
    auto tracker = device->findStream("tracker").reader(StreamReader::ReadMode::Lossless);
    auto sequence = device->findStream("sequence").reader(StreamReader::ReadMode::Lossless);
    auto rf = device->findStream("rf").writer();
    std::optional<StreamWriter> pmc;
    if (correct_motion) {
        auto writer = device->findStream("pmc").writer();
        if (!writer) {
            return scan;
        }
        pmc.emplace(std::move(*writer));
    }
    if (!kspace || !tracker || !sequence || !rf) {
        return scan;
    }
    // The feedback of TR 1 is the first the client can send; TR 0 plays what is there before the start
    if (!write_feedback(*rf, {1.0, 0.0}) || (pmc && !write_feedback(*pmc, {1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0}))) {
        return scan;
    }
    if (!device->start().ok()) {
        return scan;
    }
    for (std::size_t tr = 0; tr < kMatrix; ++tr) {
        auto view = kspace->acquire(kMatrix, 10s, kMatrix);
        if (!view) {
            return scan;
        }
        for (std::size_t i = 0; i < view->segments().size(); ++i) {
            MRReadoutHeader header;
            std::memcpy(&header, view->segmentPayload(i).data(), sizeof(header));
            scan.headers.push_back(header);
            scan.segments.push_back(view->segments()[i]);
        }
        std::size_t s = 0;
        for (std::size_t p = 0; p < view->partCount(); ++p) {
            for (std::size_t i = 0; i < view->part(p).samples; ++i, ++s) {
                std::complex<float> value;
                std::memcpy(&value, view->part(p).at(0, i), sizeof(value));
                scan.peak[tr] = std::max(scan.peak[tr], std::abs(std::complex<double>(value)));
                scan.kspace[tr * kMatrix + s] = std::complex<double>(value);
            }
        }
        static_cast<void>(kspace->release(*view));
        const std::vector<double> pose = read_doubles(*tracker, 1, 6);
        if (pose.size() != 6) {
            return scan;
        }
        if (tr + 1 < kMatrix) {
            const double flip = eeg_trigger && tr + 1 >= 15 ? 30.0 : 0.0;
            if (!write_feedback(*rf, {1.0, flip})) {
                return scan;
            }
            if (pmc && !write_feedback(*pmc, {1.0, pose[0], pose[1], pose[2], pose[3], pose[4], pose[5]})) {
                return scan;
            }
        }
    }
    scan.sequence = read_doubles(*sequence, kMatrix, 8);
    scan.completed = scan.sequence.size() == kMatrix * 8;
    device->close();
    return scan;
}

/** The inverse DFT of the k-space of ex_mri_closed_loop's reconstructor, as magnitudes. */
std::vector<double> reconstruct(const std::vector<std::complex<double>>& kspace)
{
    const auto n = static_cast<double>(kMatrix);
    std::vector<std::complex<double>> twiddle(kPixels);
    for (std::size_t m = 0; m < kMatrix; ++m) {
        for (std::size_t p = 0; p < kMatrix; ++p) {
            twiddle[m * kMatrix + p] = std::polar(1.0, 2.0 * std::numbers::pi * (static_cast<double>(m) - 0.5 * n) * (static_cast<double>(p) - 0.5 * n) / n);
        }
    }
    std::vector<std::complex<double>> image(kPixels);
    for (std::size_t line = 0; line < kMatrix; ++line) {
        std::vector<std::complex<double>> profile(kMatrix);
        for (std::size_t s = 0; s < kMatrix; ++s) {
            for (std::size_t p = 0; p < kMatrix; ++p) {
                profile[p] += kspace[line * kMatrix + s] * twiddle[s * kMatrix + p];
            }
        }
        for (std::size_t q = 0; q < kMatrix; ++q) {
            const std::complex<double> phase = twiddle[line * kMatrix + q] / (n * n);
            for (std::size_t p = 0; p < kMatrix; ++p) {
                image[q * kMatrix + p] += profile[p] * phase;
            }
        }
    }
    std::vector<double> magnitude(kPixels);
    std::ranges::transform(image, magnitude.begin(), [](const std::complex<double>& v) { return std::abs(v); });
    return magnitude;
}

/** The normalised cross-correlation of two images. */
double fidelity(const std::vector<double>& a, const std::vector<double>& b)
{
    double meanA = 0.0;
    double meanB = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        meanA += a[i] / static_cast<double>(a.size());
        meanB += b[i] / static_cast<double>(b.size());
    }
    double ab = 0.0;
    double aa = 0.0;
    double bb = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        ab += (a[i] - meanA) * (b[i] - meanB);
        aa += (a[i] - meanA) * (a[i] - meanA);
        bb += (b[i] - meanB) * (b[i] - meanB);
    }
    return ab / std::sqrt(aa * bb);
}

double mean_over(const std::array<double, kMatrix>& values, std::size_t first, std::size_t last)
{
    double sum = 0.0;
    for (std::size_t i = first; i <= last; ++i) {
        sum += values[i];
    }
    return sum / static_cast<double>(last - first + 1);
}

/** The k-space samples of the first TR of a free-running 24-TR scan with thermal noise @p noise. */
std::vector<std::complex<double>> first_line(double noise)
{
    std::vector<std::complex<double>> line;
    auto device = AcquisitionDevice::open("blochsim://?matrix=24&pacing=free&frames=1&seed=20261205&noise=" + std::to_string(noise));
    if (!device) {
        return line;
    }
    auto kspace = device->findStream("kspace").reader(StreamReader::ReadMode::Lossless);
    if (!kspace || !device->start().ok()) {
        return line;
    }
    auto view = kspace->acquire(kMatrix, 10s, kMatrix);
    if (!view) {
        return line;
    }
    line.reserve(kMatrix);
    for (std::size_t p = 0; p < view->partCount(); ++p) {
        for (std::size_t i = 0; i < view->part(p).samples; ++i) {
            std::complex<float> value;
            std::memcpy(&value, view->part(p).at(0, i), sizeof(value));
            line.emplace_back(value);
        }
    }
    static_cast<void>(kspace->release(*view));
    device->close();
    return line;
}

/** Polls every control event of @p device. */
std::vector<DeviceControlEvent> events_of(AcquisitionDevice& device)
{
    std::vector<DeviceControlEvent> events;
    std::array<DeviceControlEvent, 64> chunk{};
    for (std::size_t n = device.pollControlEvents(chunk); n > 0; n = device.pollControlEvents(chunk)) {
        events.insert(events.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(n));
    }
    return events;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestAcqBlochsim
 *
 * @brief Tests the blochsim:// MR scanner simulation and the MRReadoutDecoder.
 */
class TestAcqBlochsim : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void streamsAndControls();
    void parityWithPrototype();
    void noiseRealPartDrawnFirst();
    void segmentHeaders();
    void decoderAcrossBlocks();
    void feedbackAppliedAtNextTR();
    void lateFeedbackKeepsState();
    void realtimeNeverWaitsForClient();
    void controlsTakeEffectAtNextTR();
    void invalidParameters();
};

//=============================================================================================================

void TestAcqBlochsim::initTestCase()
{
    QVERIFY(register_blochsim_scheme().ok());
}

//=============================================================================================================

void TestAcqBlochsim::streamsAndControls()
{
    auto device = AcquisitionDevice::open("blochsim://?matrix=24&pacing=free&frames=1");
    QVERIFY(device.hasValue());
    const std::vector<std::string> names{"kspace", "tracker", "sequence", "pmc", "pmc_capture", "rf", "rf_capture"};
    QCOMPARE(device->streams().size(), names.size());
    for (std::size_t i = 0; i < names.size(); ++i) {
        QCOMPARE(device->stream(i).info()->name, names[i]);
    }
    const auto kspace = device->findStream("kspace").info();
    QCOMPARE(kspace->format, SampleFormat::ComplexFloat32);
    QCOMPARE(kspace->geometry.kind, StreamGeometryKind::KSpace);
    QCOMPARE(kspace->geometry.shape[0], 24U);
    QCOMPARE(kspace->geometry.shape[1], 24U);
    QCOMPARE(kspace->sfreq, 2400.0);
    QCOMPARE(kspace->segmentation.mode, StreamSegmentation::Mode::Triggered);
    QCOMPARE(kspace->segmentation.headerBytes, static_cast<std::uint32_t>(sizeof(MRReadoutHeader)));
    QVERIFY(MRReadoutDecoder::decodes(*kspace));
    QVERIFY(geometry_fits(*kspace));
    QCOMPARE(kspace->channels.front().kind, StreamChannelKind::MrReceive);
    // The flip-angle request reaches a person (MR transmit), the pose does not; both underrun to zero
    QVERIFY(reaches_person(*device->findStream("rf").info()));
    QVERIFY(!reaches_person(*device->findStream("pmc").info()));
    QCOMPARE(device->findStream("rf").info()->underrunFill, UnderrunFill::Zero);
    // One clock domain: the tracker samples once per readout of 24 samples
    QCOMPARE(device->findStream("kspace").timebase().domain, device->findStream("tracker").timebase().domain);
    QCOMPARE(device->findStream("tracker").timebase().ticksPerSample, std::uint64_t{24});
    for (const char* id : {"flip", "max_flip", "tr", "te", "readout_dwell", "pmc", "scanning", "tr_index", "late_feedback", "echo_time"}) {
        QVERIFY2(device->findControl(id).has_value(), id);
    }
    QVERIFY(device->description().device.find("FLASH") != std::string::npos);
}

//=============================================================================================================

void TestAcqBlochsim::parityWithPrototype()
{
    // The four scans of ex_mri_closed_loop, with the numbers its single-file prototype prints for the same settings
    const Scan closed = run_scan(true, true, true);
    const Scan open = run_scan(true, true, false);
    const Scan stillTrigger = run_scan(false, true, true);
    const Scan still = run_scan(false, false, true);
    for (const Scan* scan : {&closed, &open, &stillTrigger, &still}) {
        QVERIFY(scan->completed);
    }
    constexpr std::array<double, kMatrix> prototypeStill{0.241608210218, 1.460994914281, 1.313086592600, 1.201563025847, 1.444064702956, 1.319810426492,
                                                         1.567015099810, 1.673637460645, 2.124426654065, 2.848249828116, 3.104701543917, 12.756947173564,
                                                         23.784132361970, 12.437970645413, 3.066419312204, 2.312463136649, 1.757214345400, 1.554293064652,
                                                         1.175837203686, 0.950651767909, 1.161342391437, 0.864521840681, 0.877575289940, 0.895625258384};
    for (std::size_t tr = 0; tr < kMatrix; ++tr) {
        QVERIFY2(std::abs(still.peak[tr] - prototypeStill[tr]) < 1e-6 * prototypeStill[tr], qPrintable(QString("TR %1: %2").arg(tr).arg(still.peak[tr], 0, 'g', 15)));
    }
    std::array<double, kMatrix> closedRatio{};
    std::array<double, kMatrix> openRatio{};
    for (std::size_t tr = 0; tr < kMatrix; ++tr) {
        closedRatio[tr] = closed.peak[tr] / still.peak[tr];
        openRatio[tr] = open.peak[tr] / still.peak[tr];
    }
    double uncorrected = 0.0;
    for (std::size_t tr = 7; tr < 15; ++tr) {
        uncorrected = std::max(uncorrected, std::abs(openRatio[tr] - 1.0));
    }
    const std::vector<double> reference = reconstruct(stillTrigger.kspace);
    const double closedFidelity = fidelity(reconstruct(closed.kspace), reference);
    const double openFidelity = fidelity(reconstruct(open.kspace), reference);
    const auto near = [](double value, double expected) {
        return std::abs(value - expected) < 1e-6 * std::max(1.0, std::abs(expected));
    };
    QVERIFY2(near(mean_over(closedRatio, 7, 14), 0.999697526651), qPrintable(QString::number(mean_over(closedRatio, 7, 14), 'g', 15)));
    QVERIFY2(near(uncorrected, 0.125676132885), qPrintable(QString::number(uncorrected, 'g', 15)));
    QVERIFY2(near(mean_over(closedRatio, 15, 23), 1.424610584339), qPrintable(QString::number(mean_over(closedRatio, 15, 23), 'g', 15)));
    QVERIFY2(near(closedRatio[15], 1.912800563062), qPrintable(QString::number(closedRatio[15], 'g', 15)));
    QVERIFY2(near(closedFidelity, 0.999999851920), qPrintable(QString::number(closedFidelity, 'g', 15)));
    QVERIFY2(near(openFidelity, 0.966945855966), qPrintable(QString::number(openFidelity, 'g', 15)));

    // The sequence: TE 1.35 ms, 1.43 ms once the axes turned (derated prephasing), 1.41 ms with the 30 deg pulse; the
    // reactive graph recomputes 11 nodes for the first TR, 3 on a plain TR, 6 for a new pose and 8 for the trigger
    const auto played = [&closed](std::size_t tr, std::size_t channel) {
        return closed.sequence[tr * 8 + channel];
    };
    QVERIFY(std::abs(played(6, 1) - 1.35e-3) < 1e-9);
    QVERIFY(std::abs(played(7, 1) - 1.43e-3) < 1e-9);
    QVERIFY(std::abs(played(15, 1) - 1.41e-3) < 1e-9);
    QCOMPARE(played(0, 6), 11.0);
    QCOMPARE(played(6, 6), 3.0);
    QCOMPARE(played(7, 6), 6.0);
    QCOMPARE(played(15, 6), 8.0);
    QCOMPARE(played(14, 0), 15.0);
    QCOMPARE(played(15, 0), 30.0);
    QVERIFY(std::abs(played(7, 5) - 15.0) < 1e-9);
    double peakGradient = 0.0;
    double peakSlew = 0.0;
    for (const Scan* scan : {&closed, &open, &stillTrigger, &still}) {
        for (std::size_t tr = 0; tr < kMatrix; ++tr) {
            peakGradient = std::max(peakGradient, scan->sequence[tr * 8 + 3]);
            peakSlew = std::max(peakSlew, scan->sequence[tr * 8 + 4]);
            QCOMPARE(scan->sequence[tr * 8 + 7], 0.0); // no feedback was late
        }
    }
    QVERIFY2(near(peakGradient, 0.039977183216), qPrintable(QString::number(peakGradient, 'g', 15)));
    QVERIFY2(near(peakSlew, 148.624903494), qPrintable(QString::number(peakSlew, 'g', 15)));
}

//=============================================================================================================

void TestAcqBlochsim::noiseRealPartDrawnFirst()
{
    // Each sample takes two draws of Box-Muller on mt19937_64, the first for the real part, whatever order the compiler
    // evaluates function arguments in (GCC swapped them once, so its TR 0 missed the prototype by 13 %)
    const std::vector<std::complex<double>> noisy = first_line(0.1);
    const std::vector<std::complex<double>> clean = first_line(0.0);
    QCOMPARE(noisy.size(), kMatrix);
    QCOMPARE(clean.size(), kMatrix);
    std::mt19937_64 engine(20261205); // NOLINT(bugprone-random-generator-seed): the device's seed, to reproduce its noise
    for (std::size_t s = 0; s < kMatrix; ++s) {
        const double u1 = (static_cast<double>(engine() >> 11) + 0.5) * 0x1.0p-53;
        const double u2 = static_cast<double>(engine() >> 11) * 0x1.0p-53;
        const double radius = std::sqrt(-2.0 * std::log(u1));
        const std::complex<double> expected(0.1 * radius * std::cos(2.0 * std::numbers::pi * u2), 0.1 * radius * std::sin(2.0 * std::numbers::pi * u2));
        const std::complex<double> drawn = noisy[s] - clean[s];
        QVERIFY2(std::abs(drawn - expected) < 1e-5, qPrintable(QString("sample %1: %2, %3").arg(s).arg(drawn.real()).arg(drawn.imag())));
    }
}

//=============================================================================================================

void TestAcqBlochsim::segmentHeaders()
{
    const Scan closed = run_scan(true, false, true);
    QVERIFY(closed.completed);
    QCOMPARE(closed.headers.size(), kMatrix);
    const double dk = 1.0 / 0.220;
    for (std::size_t tr = 0; tr < kMatrix; ++tr) {
        const MRReadoutHeader& header = closed.headers[tr];
        const SegmentHeader& segment = closed.segments[tr];
        QCOMPARE(segment.firstSample, static_cast<std::uint64_t>(tr * kMatrix));
        QCOMPARE(segment.sampleCount, static_cast<std::uint32_t>(kMatrix));
        QCOMPARE(segment.counter, static_cast<std::uint64_t>(tr));
        QCOMPARE(header.scanCounter, static_cast<std::uint32_t>(tr));
        QCOMPARE(header.line, static_cast<std::uint16_t>(tr));
        QCOMPARE(header.sampleCount, static_cast<std::uint16_t>(kMatrix));
        QCOMPARE((header.flags & MRReadoutHeader::kFirstInSlice) != 0, tr == 0);
        QCOMPARE((header.flags & MRReadoutHeader::kLastInSlice) != 0, tr == kMatrix - 1);
        QVERIFY(std::abs(header.kStart[0] + 12.0 * dk) < 1e-9);
        QVERIFY(std::abs(header.kStart[1] - (static_cast<double>(tr) - 12.0) * dk) < 1e-9);
        QVERIFY(std::abs(header.kStep[0] - dk) < 1e-9);
        // The gradient monitor, turned back into the logical frame with the header's directions, agrees with the declaration
        const std::array<const std::array<float, 3>*, 3> directions{&header.readDir, &header.phaseDir, &header.sliceDir};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const std::array<float, 3>& d = *directions[axis];
            const double start = d[0] * header.monitoredKStart[0] + d[1] * header.monitoredKStart[1] + d[2] * header.monitoredKStart[2];
            const double step = d[0] * header.monitoredKStep[0] + d[1] * header.monitoredKStep[1] + d[2] * header.monitoredKStep[2];
            QVERIFY2(std::abs(start - header.kStart[axis]) < 1e-3 * dk, qPrintable(QString("TR %1 axis %2").arg(tr).arg(axis)));
            QVERIFY(std::abs(step - header.kStep[axis]) < 1e-3 * dk);
        }
        // The read direction turns with the head from TR 7 on
        QCOMPARE(std::abs(header.readDir[1]) > 0.2F, tr >= 7);
    }
}

//=============================================================================================================

void TestAcqBlochsim::decoderAcrossBlocks()
{
    auto device = AcquisitionDevice::open("blochsim://?matrix=16&pacing=free&frames=1");
    QVERIFY(device.hasValue());
    const SampleStream stream = device->findStream("kspace");
    MRReadoutDecoder decoder(*stream.info());
    QVERIFY(decoder.isValid());
    QCOMPARE(decoder.rows(), 2 + MRReadoutDecoder::kTrajectoryRows);
    QVERIFY(!MRReadoutDecoder().isValid());
    auto reader = stream.reader(StreamReader::ReadMode::Lossless);
    QVERIFY(reader.hasValue());
    QVERIFY(device->start().ok());
    // Blocks of 10 samples: readouts of 16 span blocks, the decoder carries the header
    const std::size_t rows = decoder.rows();
    std::vector<double> block(rows * 10);
    std::size_t sample = 0;
    while (sample < 256) {
        auto view = reader->acquire(10, 10s, 10);
        QVERIFY(view.hasValue());
        const std::size_t count = view->sampleCount();
        QVERIFY(decoder.decode(*view, StridedMatrixRef<double>::columnMajor(block.data(), rows, count)).ok());
        for (std::size_t s = 0; s < count; ++s, ++sample) {
            const double* column = block.data() + s * rows;
            const std::size_t line = sample / 16;
            const auto readout = static_cast<double>(line);
            const auto index = static_cast<double>(sample % 16);
            QCOMPARE(column[2 + 6], readout);
            QCOMPARE(column[2 + 7], index);
            QCOMPARE(column[2 + 8], 16.0);
            QVERIFY(std::abs(column[2 + 0] - (index - 8.0)) < 1e-9);   // kx in cycles per field of view
            QVERIFY(std::abs(column[2 + 1] - (readout - 8.0)) < 1e-9); // ky
            QVERIFY(std::abs(column[2 + 3] - column[2 + 0]) < 1e-3);   // measured kx
            QVERIFY(std::abs(column[2 + 4] - column[2 + 1]) < 1e-3);   // measured ky
        }
        static_cast<void>(reader->release(*view));
    }
    // A matrix with too few rows is refused
    MRReadoutDecoder other(*stream.info());
    std::vector<double> small(3);
    SampleBlock empty;
    QCOMPARE(other.decode(empty, StridedMatrixRef<double>::columnMajor(small.data(), 3, 1)).code(), StreamErrorCode::ShapeMismatch);
}

//=============================================================================================================

void TestAcqBlochsim::feedbackAppliedAtNextTR()
{
    auto device = AcquisitionDevice::open("blochsim://?matrix=8&pacing=lockstep&frames=1");
    QVERIFY(device.hasValue());
    auto kspace = device->findStream("kspace").reader(StreamReader::ReadMode::Lossless);
    auto sequence = device->findStream("sequence").reader(StreamReader::ReadMode::Lossless);
    auto capture = device->findStream("rf_capture").reader(StreamReader::ReadMode::Lossless);
    auto rf = device->findStream("rf").writer();
    QVERIFY(kspace.hasValue() && sequence.hasValue() && capture.hasValue() && rf.hasValue());
    QVERIFY(write_feedback(*rf, {1.0, 0.0}));
    QVERIFY(device->start().ok());
    for (std::size_t tr = 0; tr < 8; ++tr) {
        auto view = kspace->acquire(8, 10s, 8);
        QVERIFY(view.hasValue());
        static_cast<void>(kspace->release(*view));
        if (tr + 1 < 8) {
            // Only the feedback for TR 5 asks for 40 degrees
            QVERIFY(write_feedback(*rf, {1.0, tr + 1 == 5 ? 40.0 : 0.0}));
        }
    }
    const std::vector<double> played = read_doubles(*sequence, 8, 8);
    QCOMPARE(played.size(), std::size_t{64});
    for (std::size_t tr = 0; tr < 8; ++tr) {
        QCOMPARE(played[tr * 8], tr == 5 ? 40.0 : 15.0);
        QCOMPARE(played[tr * 8 + 7], 0.0);
    }
    // The recording holds what the sequence applied, one sample per TR
    const std::vector<double> recorded = read_doubles(*capture, 8, 2);
    QCOMPARE(recorded.size(), std::size_t{16});
    QCOMPARE(recorded[5 * 2 + 1], 40.0);
    QCOMPARE(recorded[4 * 2 + 1], 0.0);
}

//=============================================================================================================

void TestAcqBlochsim::lateFeedbackKeepsState()
{
    auto device = AcquisitionDevice::open("blochsim://?matrix=8&pacing=lockstep&frames=1&lockstep_timeout=20");
    QVERIFY(device.hasValue());
    auto sequence = device->findStream("sequence").reader(StreamReader::ReadMode::Lossless);
    auto capture = device->findStream("rf_capture").reader(StreamReader::ReadMode::Lossless);
    auto rf = device->findStream("rf").writer();
    QVERIFY(sequence.hasValue() && capture.hasValue() && rf.hasValue());
    // One request before the start, then the client falls silent
    QVERIFY(write_feedback(*rf, {1.0, 30.0}));
    QVERIFY(device->start().ok());
    const std::vector<double> played = read_doubles(*sequence, 8, 8);
    QCOMPARE(played.size(), std::size_t{64});
    for (std::size_t tr = 0; tr < 8; ++tr) {
        QCOMPARE(played[tr * 8], 30.0);                    // the last request stays in effect
        QCOMPARE(played[tr * 8 + 7], tr == 0 ? 0.0 : 1.0); // every later TR is late
    }
    const std::vector<double> recorded = read_doubles(*capture, 8, 2);
    QCOMPARE(recorded.size(), std::size_t{16});
    QCOMPARE(recorded[0], 1.0);
    for (std::size_t tr = 1; tr < 8; ++tr) {
        QCOMPARE(recorded[tr * 2], 0.0); // underrun to zero: not valid
    }
    auto late = device->read("late_feedback");
    QVERIFY(late.hasValue());
    QCOMPARE(std::get<std::int64_t>(*late), std::int64_t{7});
    std::size_t warnings = 0;
    for (const DeviceControlEvent& event : events_of(*device)) {
        if (event.kind == DeviceControlEventKind::Alert && event.severity == ControlSeverity::Warning) {
            ++warnings;
            QVERIFY(event.message().find("rf") != std::string_view::npos);
        }
    }
    QCOMPARE(warnings, std::size_t{7});
}

//=============================================================================================================

void TestAcqBlochsim::realtimeNeverWaitsForClient()
{
    // 16 TRs of 4 ms in real time; the client sends one request and then nothing: the sequence goes on regardless
    auto device = AcquisitionDevice::open("blochsim://?matrix=8&tr=4&frames=2&feedback_lead=0.5");
    QVERIFY(device.hasValue());
    auto kspace = device->findStream("kspace").reader(StreamReader::ReadMode::Lossless);
    auto rf = device->findStream("rf").writer();
    QVERIFY(kspace.hasValue() && rf.hasValue());
    QVERIFY(write_feedback(*rf, {1.0, 20.0}));
    // The schedule counts from the start: line k ends after k TRs, even when a late reader finds lines waiting
    const auto start = std::chrono::steady_clock::now();
    QVERIFY(device->start().ok());
    auto first = kspace->acquire(8, 10s, 8);
    QVERIFY(first.hasValue());
    static_cast<void>(kspace->release(*first));
    std::size_t lines = 1;
    while (lines < 16) {
        auto view = kspace->acquire(8, 10s, 8);
        QVERIFY(view.hasValue());
        static_cast<void>(kspace->release(*view));
        ++lines;
    }
    // Paced by the clock: the 16th line ends at least 15 x 4 ms after the start (a slow runner only takes longer)
    QVERIFY(std::chrono::steady_clock::now() - start >= 60ms);
    QCOMPARE(std::get<std::int64_t>(*device->read("late_feedback")), std::int64_t{15});
}

//=============================================================================================================

void TestAcqBlochsim::controlsTakeEffectAtNextTR()
{
    auto device = AcquisitionDevice::open("blochsim://?matrix=8&pacing=free&frames=1");
    QVERIFY(device.hasValue());
    auto sequence = device->findStream("sequence").reader(StreamReader::ReadMode::Lossless);
    QVERIFY(sequence.hasValue());
    QVERIFY(device->write("flip", 25.0).ok());
    QVERIFY(device->write("te", 5.0).ok());
    QVERIFY(device->write("readout_dwell", 20.0).ok());
    QVERIFY(!device->write("readout_dwell", 1000.0).ok());
    QVERIFY(device->write("tr", 12.0).ok());
    QCOMPARE(device->findStream("kspace").info()->sfreq, 8.0 / 0.012);
    QCOMPARE(device->findStream("tracker").info()->sfreq, 1.0 / 0.012);
    QCOMPARE(std::get<double>(*device->read("flip")), 25.0);
    QVERIFY(!device->write("tr", 1.0).ok());
    QVERIFY(device->start().ok());
    QVERIFY(!device->write("tr", 20.0).ok()); // not while running
    const std::vector<double> played = read_doubles(*sequence, 8, 8);
    QCOMPARE(played.size(), std::size_t{64});
    QCOMPARE(played[0], 25.0);
    QVERIFY(std::abs(played[1] - 5e-3) < 1e-5);
    QVERIFY(std::abs(std::get<double>(*device->read("echo_time")) - 5.0) < 1e-2);
    QCOMPARE(std::get<std::int64_t>(*device->read("tr_index")), std::int64_t{8});
    std::size_t changes = 0;
    for (const DeviceControlEvent& event : events_of(*device)) {
        changes += event.kind == DeviceControlEventKind::ValueChanged ? 1 : 0;
    }
    QVERIFY(changes >= 4);
}

//=============================================================================================================

void TestAcqBlochsim::invalidParameters()
{
    for (const char* uri : {"blochsim://?matrix=23", "blochsim://?sequence=epi", "blochsim://?pacing=fast", "blochsim://?motion=7", "blochsim://?motion=a:1",
                            "blochsim://?tr=1", "blochsim://target"}) {
        QVERIFY2(!AcquisitionDevice::open(uri).hasValue(), uri);
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestAcqBlochsim)
#include "test_acq_blochsim.moc"
