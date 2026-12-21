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
 * (mnecpp_truth_raw.fif); make_xdf_oracle.py does the same with pyxdf for XDF. This test writes the files again,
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
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/raw_reader.h>
#include <mne/io/raw_writer.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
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

/** What MNE-Python reads from one written file, besides its data. */
struct Expectation
{
    const char* file; // the written file (for BrainVision the header)
    std::function<RawWriterOptions()> options;
    bool deterministic;                             // byte-identical on every write
    std::vector<std::string> types;                 // channel types as MNE-Python infers them
    std::vector<std::string> descriptions;          // annotation descriptions as MNE-Python reads them
    double onsetShift;                              // first_samp / sfreq for formats that start at their first sample
    std::function<double(Index, double)> tolerance; // the largest error of channel c at absolute value v
    std::vector<Index> exact;                       // channels outside the stated resolution on purpose (saturated), not checked
};

double float32_error(double value)
{
    return std::abs(value) * 0x1p-24;
}

std::vector<Expectation> expectations()
{
    const std::vector<std::string> fiffTypes = {"eeg", "eeg", "eeg", "eeg", "eog", "stim"};
    const std::vector<std::string> bvTypes = {"eeg", "eeg", "eeg", "eeg", "eeg", "stim"}; // BrainVision has no channel types; MNE-Python finds STI 014
    const std::vector<std::string> plain = {"standard", "target", "BAD_motion"};
    const std::vector<std::string> comments = {"Comment/standard", "Comment/target", "Comment/BAD_motion"};
    return {
        {"mnecpp_raw.fif", [] { return RawWriterOptions(); }, false, fiffTypes, plain, 0.0, [](Index, double v) { return float32_error(v); }, {}},
        {"mnecpp_float32.vhdr", [] { return RawWriterOptions(); }, true, bvTypes, comments, 0.5,
         // float32 in units of 0.1 uV, read back in single precision by MNE-Python's scaling
         [](Index, double v) { return 2.0 * float32_error(v); },
         {}},
        {"mnecpp_int16.vhdr", [] {
             RawWriterOptions o;
             o.sampleType = RawSampleType::Int16;
             return o; }, true, bvTypes, comments, 0.5,
         // rounded to steps of 0.1 uV
         [](Index, double v) { return 0.5e-7 + 2.0 * float32_error(v); },
         {5}},
    };
}

JSONDocument load(const std::filesystem::path& path)
{
    return JSONDocument::from_json(read_text_file(path).value_or(std::string()));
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

private:
    TemporaryDirectory m_dir{"test_io_raw_writer_python"};
};

//=============================================================================================================

void TestIoRawWriterPython::writesTheCommittedFiles()
{
    const char* fixtures = std::getenv("MNE_CPP_RAW_WRITER_FIXTURE_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
    const std::filesystem::path out = fixtures != nullptr ? std::filesystem::path(fixtures) : m_dir.path();
    const Raw source = test::make_recording();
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
    // The FIFF files hold the time they were written in their file id: their data must not change.
    for (const char* fif : {"mnecpp_truth_raw.fif", "mnecpp_raw.fif"}) {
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
        MNE_COMPARE(read["n_times"].to_integer(), static_cast<std::int64_t>(data.cols()));
        // Formats that start at their first sample date it: meas_date + first_samp / sfreq (MNE-Python's export keeps
        // meas_date and so moves the recording by that time).
        const std::int64_t start = static_cast<std::int64_t>(source.info.meas_date[0]) * 1000000 + source.info.meas_date[1] + std::llround(e.onsetShift * 1e6);
        MNE_COMPARE(read["meas_date"].to_array()[0].to_integer() * 1000000 + read["meas_date"].to_array()[1].to_integer(), start);
        const JSONArray& annotations = read["annotations"].to_array();
        MNE_COMPARE(annotations.size(), e.descriptions.size());
        for (std::size_t i = 0; i < annotations.size(); ++i) {
            const JSONArray& a = annotations[i].to_array();
            const Annotation& want = source.annotations[i];
            MNE_VERIFY2(std::abs(a[0].to_double() - (want.onset - e.onsetShift)) < 1e-6, std::format("{} annotation {} onset {}", e.file, i, a[0].to_double()));
            MNE_VERIFY2(std::abs(a[1].to_double() - want.duration) < 1e-6, std::format("{} annotation {} duration", e.file, i));
            MNE_COMPARE(std::string(a[2].to_string()), e.descriptions[i]);
        }
        // Every channel within the resolution: the largest error MNE-Python sees against the recording.
        const JSONArray& errors = read["max_abs_error"].to_array();
        for (Index c = 0; c < data.rows(); ++c) {
            if (std::find(e.exact.begin(), e.exact.end(), c) != e.exact.end()) {
                continue;
            }
            const double largest = data.row(c).cwiseAbs().maxCoeff();
            const double error = errors[static_cast<std::size_t>(c)].to_double();
            MNE_VERIFY2(error <= e.tolerance(c, largest), std::format("{} channel {}: error {} above {}", e.file, c, error, e.tolerance(c, largest)));
        }
    }
}

//=============================================================================================================

MNE_TEST_MAIN(TestIoRawWriterPython, MNE_TEST(writesTheCommittedFiles), MNE_TEST(mnePythonReadsTheRecording))
