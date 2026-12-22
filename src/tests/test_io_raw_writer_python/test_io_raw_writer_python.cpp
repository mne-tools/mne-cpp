//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_raw_writer_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The files of the raw-data writers of mne_io as MNE-Python 1.13 (and pyxdf) read them.
 *
 * The recording of raw_writer_fixture.h (EEG, EOG and a stim channel at 1000 Hz from first_samp 500, three
 * annotations, a measurement date) is written in every format: data/mnecpp_* are those files, committed. The
 * expected values were generated with MNE-Python: data/make_raw_writer_oracle.py (the pinned reference
 * environment, MNE-Python 1.13) reads each committed file with mne.io.read_raw and writes what it reads into
 * raw_writer_oracle.json, the data as the largest error of each channel against the recording in float64
 * (mnecpp_truth_raw.fif); make_xdf_oracle.py does the same with pyxdf for XDF, make_edf_export_oracle.py records what
 * mne.export.export_raw writes into EDF and BDF (both need edfio or pyxdf, which the reference environment lacks). This test writes the files again,
 * checks that they equal the committed ones (the FIFF files, whose file id holds the time of writing, by their
 * data), and checks the oracle: channel names, types and units, sampling rate, measurement date, annotations,
 * and every channel within the resolution the writer states.
 *
 * Regenerate after a change of a writer: MNE_CPP_RAW_WRITER_FIXTURE_DIR=<this dir>/data test_io_raw_writer_python,
 * then python make_raw_writer_oracle.py (and make_xdf_oracle.py in an environment with pyxdf) in data/, and
 * scripts/parity/check_fixtures.py --update.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../test_io_raw_writer/raw_writer_fixture.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/raw.h>
#include <mne/io/edf/edf_writer.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/channel_kinds_p.h>
#include <mne/io/xdf/xdf_writer.h>
#include <mne/io/raw_reader.h>
#include <mne/io/raw_writer.h>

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
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

const std::filesystem::path kData = RAW_WRITER_TEST_DATA_DIR;

/** An annotation as MNE-Python reads it. */
struct ReadAnnotation
{
    double onset;
    double duration;
    std::string description;
};

/** What MNE-Python reads from one written file, besides its data. */
struct Expectation
{
    const char* file; // the written file (for BrainVision the header)
    std::function<RawWriterOptions()> options;
    bool deterministic;                                         // byte-identical on every write
    std::vector<std::string> types;                             // channel types as MNE-Python infers them
    std::vector<ReadAnnotation> annotations;                    // as MNE-Python reads them
    std::int64_t samples;                                       // n_times
    double startShift;                                          // seconds from meas_date to the date MNE-Python reads
    std::function<double(const Eigen::RowVectorXd&)> tolerance; // the largest error of a channel with these values
    std::vector<Index> exact;                                   // channels outside the stated resolution on purpose (saturated), not checked
};

double float32_error(const Eigen::RowVectorXd& values)
{
    return values.cwiseAbs().maxCoeff() * 0x1p-24;
}

/** Half a step of @p steps integers over the range of @p values, which the header widens to its 8 characters. */
double half_step(const Eigen::RowVectorXd& values, double steps)
{
    const double range = values.maxCoeff() - values.minCoeff();
    return 0.5 * range / steps * (1.0 + 1e-5) + 1e-15;
}

std::vector<Expectation> expectations()
{
    const std::vector<std::string> fiffTypes = {"eeg", "eeg", "eeg", "eeg", "eog", "stim"};
    // BrainVision and EDF have no channel types: MNE-Python reads EEG; read_raw_brainvision finds the stim channel
    // STI 014 by its name, read_raw_edf does not.
    const std::vector<std::string> eegTypes = {"eeg", "eeg", "eeg", "eeg", "eeg", "stim"};
    const std::vector<std::string> edfTypes(6, "eeg");
    const std::vector<ReadAnnotation> plain = {{0.75, 0.0, "standard"}, {1.75, 0.25, "target"}, {2.5, 0.5, "BAD_motion"}};
    // From the first sample of the file, which starts at first_samp / sfreq = 0.5 s
    const std::vector<ReadAnnotation> comments = {{0.25, 0.0, "Comment/standard"}, {1.25, 0.25, "Comment/target"}, {2.0, 0.5, "Comment/BAD_motion"}};
    std::vector<ReadAnnotation> edf = {{0.25, 0.0, "standard"}, {1.25, 0.25, "target"}, {2.0, 0.5, "BAD_motion"}, {3.5, 0.5, "BAD_ACQ_SKIP"}};
    const auto withType = [](RawSampleType type) {
        return [type] {
            RawWriterOptions o;
            o.sampleType = type;
            return o;
        };
    };
    return {
        {"mnecpp_raw.fif", withType(RawSampleType::Float32), false, fiffTypes, plain, 3500, 0.0, float32_error, {}},
        // float32 in units of 0.1 uV, scaled back by MNE-Python in single precision
        {"mnecpp_float32.vhdr", withType(RawSampleType::Float32), true, eegTypes, comments, 3500, 0.5, [](const Eigen::RowVectorXd& v) { return 2.0 * float32_error(v); }, {}},
        // rounded to steps of 0.1 uV; the stim channel (1 V, 2 V) saturates at 32767 steps
        {"mnecpp_int16.vhdr", withType(RawSampleType::Int16), true, eegTypes, comments, 3500, 0.5, [](const Eigen::RowVectorXd& v) { return 0.5e-7 + 2.0 * float32_error(v); }, {5}},
        // whole records of 1 s: the last 0.5 s padded; MNE-Python reads the start time without its fraction of a second
        {"mnecpp.edf", [] { return RawWriterOptions(); }, true, edfTypes, edf, 4000, 0.5 - 0.623456, [](const Eigen::RowVectorXd& v) { return half_step(v, 65534.0); }, {}},
        {"mnecpp.bdf", [] { return RawWriterOptions(); }, true, edfTypes, edf, 4000, 0.5 - 0.623456, [](const Eigen::RowVectorXd& v) { return half_step(v, 16777214.0); }, {}},
    };
}

JSONDocument load(const std::filesystem::path& path)
{
    return JSONDocument::from_json(read_text_file(path).value_or(std::string()));
}

/** A header field of every signal of an EDF/BDF file but the annotation signal, and the SHA-256 of their samples. */
struct EdfSignals
{
    std::vector<std::vector<std::string>> fields; // label, dimension, pmin, pmax, dmin, dmax, prefiltering, samples
    std::string duration;
    std::string sha256;
};

EdfSignals edf_signals(const std::filesystem::path& path)
{
    const std::vector<std::byte> bytes = read_file_bytes(path).value_or(std::vector<std::byte>());
    const std::string data(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    EdfSignals out;
    if (data.size() < 256) {
        return out;
    }
    const auto text = [&](std::size_t at, std::size_t width) {
        std::string value = data.substr(at, width);
        value.erase(value.find_last_not_of(' ') + 1);
        return value;
    };
    const std::size_t headerBytes = std::stoul(text(184, 8));
    out.duration = text(244, 8);
    const std::size_t ns = std::stoul(text(252, 4));
    std::vector<std::vector<std::string>> all;
    std::size_t offset = 256;
    for (std::size_t width : {16, 80, 8, 8, 8, 8, 8, 80, 8, 32}) {
        std::vector<std::string> values;
        for (std::size_t i = 0; i < ns; ++i) {
            values.push_back(text(offset + i * width, width));
        }
        all.push_back(values);
        offset += ns * width;
    }
    const std::size_t width = iequals(utf8_from_path(path.extension()), ".bdf") ? 3 : 2;
    std::vector<std::size_t> samples;
    std::size_t record = 0;
    for (const std::string& n : all[8]) {
        samples.push_back(std::stoul(n));
        record += samples.back() * width;
    }
    const auto isAnnotation = [&](std::size_t i) {
        return all[0][i] == "EDF Annotations" || all[0][i] == "BDF Annotations";
    };
    for (std::size_t f : {0, 2, 3, 4, 5, 6, 7, 8}) {
        std::vector<std::string> values;
        for (std::size_t i = 0; i < ns; ++i) {
            if (!isAnnotation(i)) {
                values.push_back(all[f][i]);
            }
        }
        out.fields.push_back(values);
    }
    SHA256 hash;
    for (std::size_t start = headerBytes; start + record <= bytes.size(); start += record) {
        std::size_t at = start;
        for (std::size_t i = 0; i < ns; ++i) {
            if (!isAnnotation(i)) {
                hash.update(std::span(bytes).subspan(at, samples[i] * width));
            }
            at += samples[i] * width;
        }
    }
    out.sha256 = to_hex(hash.digest());
    return out;
}

/** The fNIRS stream of the XDF file with two streams: HbO and HbR of two channels at 10 Hz. */
Info nirs_info()
{
    Info nirs;
    nirs.sfreq = 10.0f;
    for (int c = 0; c < 4; ++c) {
        const std::string name = std::format("S1_D{} {}", c / 2 + 1, c % 2 == 0 ? "hbo" : "hbr");
        nirs.chs.push_back(mne::detail::make_channel(name, c % 2 == 0 ? "hbo" : "hbr", c));
        nirs.ch_names.push_back(name);
    }
    nirs.nchan = 4;
    return nirs;
}

/** HbO and HbR in mol/l: 1e-6 * (c + sin(0.1 s)), as make_xdf_oracle.py computes them. */
MatrixXd nirs_data()
{
    MatrixXd hb(4, 35);
    for (Index s = 0; s < hb.cols(); ++s) {
        for (Index c = 0; c < 4; ++c) {
            hb(c, s) = 1e-6 * (static_cast<double>(c) + std::sin(0.1 * static_cast<double>(s)));
        }
    }
    return hb;
}

/**
 * The recording and an fNIRS stream in one XDF file, as LabRecorder records two devices: blocks of 0.5 s with the
 * time stamps of their clocks (the fNIRS clock 0.25 s behind), a clock offset per block of the fNIRS stream, and
 * the annotations as markers.
 */
Expected<void> write_streams(const std::filesystem::path& path, const Raw& source)
{
    MatrixXd data, times;
    if (!source.read_raw_segment(data, times)) {
        return fail(ErrorCode::Io, "cannot read the recording");
    }
    const MatrixXd hb = nirs_data();
    XDFWriter writer;
    RawWriterOptions options;
    options.firstSample = source.first_samp;
    if (auto e = writer.begin(path, source.info, options); !e) {
        return e;
    }
    if (auto e = writer.add_stream(nirs_info()); !e) {
        return std::unexpected(e.error());
    }
    for (Index block = 0; block < 7; ++block) {
        const double t = 1000.0 + 0.5 * static_cast<double>(block);
        if (auto e = writer.append(0, RawBlockView::of(data.middleCols(block * 500, 500), RawBlockUnits::Physical).with_time(t)); !e) {
            return e;
        }
        if (auto e = writer.append(1, RawBlockView::of(hb.middleCols(block * 5, 5), RawBlockUnits::Physical).with_time(t - 0.25)); !e) {
            return e;
        }
        if (auto e = writer.clock_offset(1, t, 0.25); !e) {
            return e;
        }
    }
    const std::vector<Annotation> annotations(source.annotations.begin(), source.annotations.end());
    if (auto e = writer.annotate(annotations); !e) {
        return e;
    }
    return writer.finish();
}

/** Use identical float64 input for byte comparisons: libm sine and fused multiply-add can differ in the last bits. */
bool use_reference_samples(Raw& synthetic, const std::filesystem::path& file)
{
    const auto reference = read_raw_fif(file);
    MatrixXd expected, generated, times;
    if (!reference || reference->first_samp != synthetic.first_samp || reference->last_samp != synthetic.last_samp ||
        reference->info.ch_names != synthetic.info.ch_names || !reference->read_raw_segment(expected, times) ||
        !synthetic.read_raw_segment(generated, times) || expected.rows() != generated.rows() || expected.cols() != generated.cols()) {
        return false;
    }
    for (Index row = 0; row < expected.rows(); ++row) {
        const double tolerance = 8.0 * std::numeric_limits<double>::epsilon() * expected.row(row).cwiseAbs().maxCoeff();
        if (!((generated.row(row) - expected.row(row)).cwiseAbs().array() <= tolerance).all()) {
            return false;
        }
    }
    synthetic.source = std::make_unique<test::MatrixRawSource>(std::move(expected));
    return true;
}

/** The files of a written recording: a BrainVision header with its marker and data files. */
std::vector<std::filesystem::path> parts(const std::filesystem::path& file)
{
    std::vector<std::filesystem::path> all{file};
    if (iequals(utf8_from_path(file.extension()), ".vhdr")) {
        all.push_back(std::filesystem::path(file).replace_extension(".vmrk"));
        all.push_back(std::filesystem::path(file).replace_extension(".eeg"));
    }
    return all;
}

} // namespace

//=============================================================================================================
/**
 * Tests the files of the raw-data writers against what MNE-Python reads from them.
 */
class TestIoRawWriterPython
{
public:
    void writesTheCommittedFiles();
    void mnePythonReadsTheRecording();
    void pyxdfReadsTheStreams();

private:
    TemporaryDirectory m_dir{"test_io_raw_writer_python"};
};

//=============================================================================================================

void TestIoRawWriterPython::writesTheCommittedFiles()
{
    const char* fixtures = std::getenv("MNE_CPP_RAW_WRITER_FIXTURE_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
    const std::filesystem::path out = fixtures != nullptr ? std::filesystem::path(fixtures) : m_dir.path();
    Raw source = test::make_recording();
    Raw nirs = test::make_nirs_recording();
    if (!fixtures) {
        MNE_VERIFY(use_reference_samples(source, kData / "mnecpp_truth_raw.fif"));
        MNE_VERIFY(use_reference_samples(nirs, kData / "mnecpp_nirs_truth_raw.fif"));
    }
    RawWriterOptions truth;
    truth.sampleType = RawSampleType::Float64;
    MNE_VERIFY(write_raw(out / "mnecpp_truth_raw.fif", source, truth).has_value());
    for (const Expectation& e : expectations()) {
        MNE_VERIFY2(write_raw(out / e.file, source, e.options()).has_value(), e.file);
        if (e.deterministic) {
            for (const std::filesystem::path& part : parts(out / e.file)) {
                const std::filesystem::path committed = kData / part.filename();
                MNE_VERIFY2(read_file_bytes(part).value() == read_file_bytes(committed).value(),
                            utf8_from_path(part.filename()) + ": the bytes changed; regenerate the fixtures and the oracle");
            }
        }
    }
    // SNIRF: an fNIRS recording (its float64 truth next to it), byte for byte as committed.
    MNE_VERIFY(write_raw(out / "mnecpp_nirs_truth_raw.fif", nirs, truth).has_value());
    MNE_VERIFY(write_raw(out / "mnecpp.snirf", nirs).has_value());
    MNE_VERIFY2(read_file_bytes(out / "mnecpp.snirf").value() == read_file_bytes(kData / "mnecpp.snirf").value(), "mnecpp.snirf: the bytes changed; regenerate the fixtures and the oracle");
    // XDF: the recording alone (write_raw), and with an fNIRS stream; both byte for byte as committed.
    MNE_VERIFY(write_raw(out / "mnecpp.xdf", source).has_value());
    MNE_VERIFY(write_streams(out / "mnecpp_streams.xdf", source).has_value());
    for (const char* xdf : {"mnecpp.xdf", "mnecpp_streams.xdf"}) {
        MNE_VERIFY2(read_file_bytes(out / xdf).value() == read_file_bytes(kData / xdf).value(), std::string(xdf) + ": the bytes changed; regenerate the fixtures and the oracle");
    }
    // A recording cut off by a crash: an EDF file before finish(), -1 data records in its header.
    {
        MatrixXd data, times;
        MNE_VERIFY(source.read_raw_segment(data, times));
        EDFWriter writer;
        RawWriterOptions options;
        options.firstSample = source.first_samp;
        MNE_VERIFY(writer.begin(m_dir.file_path("unfinished.edf"), source.info, options).has_value());
        const std::vector<Annotation> annotations(source.annotations.begin(), source.annotations.end());
        MNE_VERIFY(writer.annotate(annotations).has_value()); // into the next data record written
        MNE_VERIFY(writer.append(0, RawBlockView::of(data.leftCols(2500), RawBlockUnits::Physical)).has_value());
        MNE_VERIFY(write_file_bytes(out / "mnecpp_unfinished.edf", read_file_bytes(m_dir.file_path("unfinished.edf")).value()).has_value());
        MNE_VERIFY(read_file_bytes(out / "mnecpp_unfinished.edf").value() == read_file_bytes(kData / "mnecpp_unfinished.edf").value());
    }
    // The FIFF files hold the time they were written in their file id: their data must not change.
    for (const char* fif : {"mnecpp_truth_raw.fif", "mnecpp_raw.fif", "mnecpp_nirs_truth_raw.fif"}) {
        MatrixXd written, committed, times;
        MNE_VERIFY(read_raw_fif(out / fif).value().read_raw_segment(written, times));
        MNE_VERIFY(read_raw_fif(kData / fif).value().read_raw_segment(committed, times));
        MNE_VERIFY2(written == committed, std::string(fif) + ": the data changed; regenerate the fixtures and the oracle");
    }
}

//=============================================================================================================

void TestIoRawWriterPython::mnePythonReadsTheRecording()
{
    const JSONDocument oracle = load(kData / "raw_writer_oracle.json");
    MNE_VERIFY2(oracle.is_object(), "raw_writer_oracle.json is missing");
    const Raw source = test::make_recording();
    MatrixXd data, times;
    MNE_VERIFY(source.read_raw_segment(data, times));
    // The samples of the float32 BrainVision file are those mne.export.export_raw writes through pybv, byte for byte.
    MNE_COMPARE(to_hex(SHA256::hash(read_file_bytes(kData / "mnecpp_float32.eeg").value())), std::string(oracle.object()["pybv_eeg_sha256"].to_string()));
    // The EDF and BDF signals are those mne.export.export_raw writes through edfio (physical_range="channelwise"):
    // the same header fields and samples, byte for byte (the start time and the annotations differ, see above).
    const JSONDocument exported = load(kData / "edf_export_oracle.json");
    MNE_VERIFY2(exported.is_object(), "edf_export_oracle.json is missing");
    for (const char* format : {"edf", "bdf"}) {
        const EdfSignals mine = edf_signals(kData / (std::string("mnecpp.") + format));
        const JSONObject& theirs = exported.object()["files"].to_object()[format].to_object();
        const char* keys[] = {"label", "dimension", "physical_min", "physical_max", "digital_min", "digital_max", "prefiltering", "samples"};
        for (std::size_t f = 0; f < 8; ++f) {
            const JSONArray& values = theirs[keys[f]].to_array();
            MNE_COMPARE(values.size(), mine.fields[f].size());
            for (std::size_t i = 0; i < values.size(); ++i) {
                MNE_COMPARE(mine.fields[f][i], std::string(values[i].to_string()));
            }
        }
        MNE_COMPARE(mine.duration, std::string(theirs["record_duration"].to_string()));
        MNE_COMPARE(mine.sha256, std::string(theirs["samples_sha256"].to_string()));
    }
    // The unfinished EDF file: MNE-Python reads its two complete records (it warns that the header's record count
    // differs) with the annotations written into them before the crash.
    {
        const JSONObject& unfinished = oracle.object()["unfinished"].to_object();
        MNE_COMPARE(unfinished["n_times"].to_integer(), std::int64_t(2000));
        MNE_COMPARE(unfinished["annotations"].to_array().size(), std::size_t(3));
        for (std::size_t i = 0; i < 3; ++i) {
            const JSONArray& a = unfinished["annotations"].to_array()[i].to_array();
            MNE_VERIFY(std::abs(a[0].to_double() - (source.annotations[i].onset - 0.5)) < 1e-6);
            MNE_COMPARE(std::string(a[2].to_string()), source.annotations[i].description);
        }
        MNE_VERIFY(std::string(unfinished["warning"].to_string()).find("Number of records from the header does not match the file size") != std::string::npos);
        const JSONArray& errors = unfinished["max_abs_error"].to_array();
        for (Index c = 0; c < data.rows(); ++c) {
            MNE_VERIFY2(errors[static_cast<std::size_t>(c)].to_double() <= half_step(data.row(c), 65534.0) * 2e3,
                        std::format("unfinished channel {}: error {}", c, errors[static_cast<std::size_t>(c)].to_double()));
        }
    }
    // SNIRF: what write_raw_snirf() wrote from the spool, read by mne.io.read_raw_snirf exactly, HbO and HbR with their
    // optodes, dated by the first sample in whole seconds (MeasurementTime as MNE-NIRS writes it), stimuli from the
    // first sample.
    {
        const Raw nirs = test::make_nirs_recording();
        const JSONObject& read = oracle.object()["files"].to_object()["mnecpp.snirf"].to_object();
        MNE_VERIFY2(!read.empty(), "mnecpp.snirf is not in the oracle");
        for (std::size_t c = 0; c < 4; ++c) {
            MNE_COMPARE(std::string(read["ch_names"].to_array()[c].to_string()), nirs.info.ch_names[c]);
            MNE_COMPARE(std::string(read["ch_types"].to_array()[c].to_string()), std::string(c % 2 == 0 ? "hbo" : "hbr"));
            MNE_COMPARE(read["max_abs_error"].to_array()[c].to_double(), 0.0);
        }
        MNE_COMPARE(read["sfreq"].to_double(), 10.0);
        MNE_COMPARE(read["n_times"].to_integer(), std::int64_t(120));
        MNE_COMPARE(read["meas_date"].to_array()[0].to_integer(), static_cast<std::int64_t>(nirs.info.meas_date[0]) + 2);
        MNE_COMPARE(read["meas_date"].to_array()[1].to_integer(), std::int64_t(0));
        const JSONArray& annotations = read["annotations"].to_array();
        MNE_COMPARE(annotations.size(), std::size_t(2));
        MNE_COMPARE(std::string(annotations[0].to_array()[2].to_string()), std::string("task"));
        MNE_COMPARE(annotations[0].to_array()[0].to_double(), 2.0);
        MNE_COMPARE(annotations[0].to_array()[1].to_double(), 5.0);
        MNE_COMPARE(std::string(annotations[1].to_array()[2].to_string()), std::string("rest"));
        MNE_COMPARE(annotations[1].to_array()[0].to_double(), 8.5);
    }
    for (const Expectation& e : expectations()) {
        const JSONObject& read = oracle.object()["files"].to_object()[e.file].to_object();
        MNE_VERIFY2(!read.empty(), std::string(e.file) + " is not in the oracle");
        const JSONArray& names = read["ch_names"].to_array();
        const JSONArray& types = read["ch_types"].to_array();
        MNE_COMPARE(names.size(), source.info.ch_names.size());
        for (std::size_t c = 0; c < names.size(); ++c) {
            MNE_COMPARE(std::string(names[c].to_string()), source.info.ch_names[c]);
            MNE_COMPARE(std::string(types[c].to_string()), e.types[c]);
        }
        MNE_COMPARE(read["sfreq"].to_double(), 1000.0);
        MNE_COMPARE(read["n_times"].to_integer(), e.samples);
        // Formats that start at their first sample date it meas_date + first_samp / sfreq (MNE-Python's export keeps
        // meas_date and so moves the recording by that time).
        const std::int64_t start = static_cast<std::int64_t>(source.info.meas_date[0]) * 1000000 + source.info.meas_date[1] + std::llround(e.startShift * 1e6);
        MNE_COMPARE(read["meas_date"].to_array()[0].to_integer() * 1000000 + read["meas_date"].to_array()[1].to_integer(), start);
        const JSONArray& annotations = read["annotations"].to_array();
        MNE_COMPARE(annotations.size(), e.annotations.size());
        for (std::size_t i = 0; i < annotations.size(); ++i) {
            const JSONArray& a = annotations[i].to_array();
            const ReadAnnotation& want = e.annotations[i];
            MNE_VERIFY2(std::abs(a[0].to_double() - want.onset) < 1e-6, std::format("{} annotation {} onset {}", e.file, i, a[0].to_double()));
            MNE_VERIFY2(std::abs(a[1].to_double() - want.duration) < 1e-6, std::format("{} annotation {} duration", e.file, i));
            MNE_COMPARE(std::string(a[2].to_string()), want.description);
        }
        // Every channel within the resolution: the largest error MNE-Python sees against the recording.
        const JSONArray& errors = read["max_abs_error"].to_array();
        for (Index c = 0; c < data.rows(); ++c) {
            if (std::find(e.exact.begin(), e.exact.end(), c) != e.exact.end()) {
                continue;
            }
            const double error = errors[static_cast<std::size_t>(c)].to_double();
            const double allowed = e.tolerance(data.row(c));
            MNE_VERIFY2(error <= allowed, std::format("{} channel {}: error {} above {}", e.file, c, error, allowed));
        }
    }
}

//=============================================================================================================

void TestIoRawWriterPython::pyxdfReadsTheStreams()
{
    // What pyxdf.load_xdf reads (make_xdf_oracle.py): the streams with their LSL descriptions, every sample within
    // float32 of the recording in microvolts, the time stamps of the blocks and the nominal rate, the fNIRS stream
    // moved onto the EEG clock by its clock offsets, the annotations as markers, and of the file cut off by a crash
    // every complete chunk.
    const JSONDocument oracle = load(kData / "xdf_oracle.json");
    MNE_VERIFY2(oracle.is_object(), "xdf_oracle.json is missing");
    const Raw source = test::make_recording();
    MatrixXd data, times;
    MNE_VERIFY(source.read_raw_segment(data, times));
    const MatrixXd hb = nirs_data();
    const std::vector<std::string> types = {"EEG", "EEG", "EEG", "EEG", "EOG", "Stim"};
    const auto checkEeg = [&](const JSONObject& stream, std::int64_t samples, double first) {
        MNE_COMPARE(std::string(stream["type"].to_string()), std::string("EEG"));
        MNE_COMPARE(stream["nominal_srate"].to_double(), 1000.0);
        MNE_COMPARE(stream["n_samples"].to_integer(), samples);
        MNE_COMPARE(stream["first_time_stamp"].to_double(), first);
        MNE_VERIFY(std::abs(stream["last_time_stamp"].to_double() - (first + static_cast<double>(samples - 1) / 1000.0)) < 1e-9);
        for (std::size_t c = 0; c < 6; ++c) {
            MNE_COMPARE(std::string(stream["labels"].to_array()[c].to_string()), source.info.ch_names[c]);
            MNE_COMPARE(std::string(stream["types"].to_array()[c].to_string()), types[c]);
            MNE_COMPARE(std::string(stream["units"].to_array()[c].to_string()), std::string(c < 5 ? "microvolts" : "n/a"));
            const double scale = c < 5 ? 1e6 : 1.0;
            MNE_VERIFY2(stream["max_abs_error"].to_array()[c].to_double() <= data.row(static_cast<Index>(c)).cwiseAbs().maxCoeff() * scale * 0x1p-24,
                        std::format("channel {}", c));
        }
    };
    const auto checkMarkers = [&](const JSONObject& stream, double first) {
        MNE_COMPARE(std::string(stream["type"].to_string()), std::string("Markers"));
        const JSONArray& markers = stream["markers"].to_array();
        MNE_COMPARE(markers.size(), source.annotations.size());
        for (std::size_t i = 0; i < markers.size(); ++i) {
            MNE_COMPARE(std::string(markers[i].to_array()[0].to_string()), source.annotations[i].description);
            MNE_COMPARE(std::stod(std::string(markers[i].to_array()[1].to_string())), source.annotations[i].duration);
            MNE_VERIFY(std::abs(stream["marker_time_stamps"].to_array()[i].to_double() - (first + source.annotations[i].onset - 0.5)) < 1e-9);
        }
    };
    const JSONObject& files = oracle.object()["files"].to_object();
    {
        // write_raw: time stamps from first_samp / sfreq = 0.5 s, the date of the first sample in the header
        const JSONObject& file = files["mnecpp.xdf"].to_object();
        MNE_COMPARE(std::string(file["datetime"].to_string()), std::string("2026-12-21T12:00:00.623456+0000"));
        MNE_COMPARE(file["streams"].to_array().size(), std::size_t(2));
        checkEeg(file["streams"].to_array()[0].to_object(), 3500, 0.5);
        MNE_COMPARE(file["streams"].to_array()[0].to_object()["footer_sample_count"].to_integer(), std::int64_t(3500));
        checkMarkers(file["streams"].to_array()[1].to_object(), 0.5);
    }
    {
        const JSONObject& file = files["mnecpp_streams.xdf"].to_object();
        MNE_COMPARE(file["streams"].to_array().size(), std::size_t(3));
        checkEeg(file["streams"].to_array()[0].to_object(), 3500, 1000.0);
        const JSONObject& nirs = file["streams"].to_array()[1].to_object();
        MNE_COMPARE(std::string(nirs["type"].to_string()), std::string("NIRS"));
        MNE_COMPARE(nirs["n_samples"].to_integer(), std::int64_t(35));
        MNE_COMPARE(nirs["clock_offsets"].to_integer(), std::int64_t(7));
        MNE_COMPARE(nirs["first_time_stamp"].to_double(), 999.75);
        MNE_COMPARE(nirs["first_time_stamp_synced"].to_double(), 1000.0); // on the EEG clock
        for (std::size_t c = 0; c < 4; ++c) {
            MNE_COMPARE(std::string(nirs["types"].to_array()[c].to_string()), std::string(c % 2 == 0 ? "HbO" : "HbR"));
            MNE_COMPARE(std::string(nirs["units"].to_array()[c].to_string()), std::string("M"));
            MNE_VERIFY(nirs["max_abs_error"].to_array()[c].to_double() <= hb.row(static_cast<Index>(c)).cwiseAbs().maxCoeff() * 0x1p-24);
        }
        checkMarkers(file["streams"].to_array()[2].to_object(), 1000.0);
    }
    {
        // Cut off at 60 %: the complete chunks of both streams, no footers.
        const JSONObject& file = files["mnecpp_streams_cut.xdf"].to_object();
        const JSONArray& streams = file["streams"].to_array();
        MNE_COMPARE(streams.size(), std::size_t(2));
        checkEeg(streams[0].to_object(), 2000, 1000.0);
        MNE_COMPARE(streams[1].to_object()["n_samples"].to_integer(), std::int64_t(20));
        MNE_VERIFY(streams[0].to_object()["footer_sample_count"].is_null());
    }
}

//=============================================================================================================

MNE_TEST_MAIN(TestIoRawWriterPython, MNE_TEST(writesTheCommittedFiles), MNE_TEST(mnePythonReadsTheRecording), MNE_TEST(pyxdfReadsTheStreams))
