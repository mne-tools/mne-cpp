//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_bci2000.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_raw_bci2k() and BCI2000Reader against mne.io.read_raw_bci2k.
 *
 * The expected values were generated with MNE-Python 1.13.2 (data/make_bci2000_oracle.py, bci2000_oracle.json):
 * mne.io.read_raw_bci2k of the first 2048 frames of the BCI2000 test recording of the MNE testing data
 * (data/bci2k_short.dat, int16, 2 channels, 256 Hz, gain 0.1 muV) and of a synthetic float32 recording with channel
 * names, gains in three units, offsets and a StimulusCode state across three bytes (data/bci2k_synthetic.dat).
 *
 * MNE-Python 1.13.2 returns the A/D values as volts and ignores the channel names of the file; MNE-CPP returns
 * (value - SourceChOffset) x SourceChGain in volts and the names of ChannelNames. The test compares MNE-CPP with
 * MNE-Python's values converted by the gains and offsets of the files, and the stimulus channel, sampling frequency,
 * samples and channel types as they are.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/core/raw.h>
#include <mne/io/bci2000/bci2000_reader.h>
#include <mne/io/raw_reader.h>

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
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;

namespace
{

std::filesystem::path data_file(const std::string& name)
{
    return std::filesystem::path(BCI2000_DATA_DIR) / name;
}

JSONDocument read_oracle()
{
    std::ifstream in(data_file("bci2000_oracle.json"));
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

MatrixXd read_all(const Raw& raw)
{
    MatrixXd data;
    MatrixXd times;
    return raw.read_raw_segment(data, times, raw.first_samp, raw.last_samp) ? data : MatrixXd();
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIoBci2000
 *
 * @brief Tests the BCI2000 reader against MNE-Python.
 */
class TestIoBci2000
{
public:
    void initTestCase();
    void testRecording();
    void testSynthetic();
    void testRefused();

private:
    JSONDocument m_oracle;
};

//=============================================================================================================

void TestIoBci2000::initTestCase()
{
    m_oracle = read_oracle();
}

//=============================================================================================================

void TestIoBci2000::testRecording()
{
    // read_raw() picks the reader by the extension .dat
    const Expected<Raw> raw = read_raw(data_file(m_oracle["file"].to_std_string()));
    MNE_VERIFY2(raw.has_value(), raw ? "" : raw.error().what());
    MNE_COMPARE(static_cast<double>(raw->info.sfreq), m_oracle["sfreq"].to_double());
    MNE_COMPARE(static_cast<std::int64_t>(raw->last_samp - raw->first_samp + 1), m_oracle["n_times"].to_integer());
    const JSONArray& names = m_oracle["ch_names"].to_array();
    MNE_COMPARE(raw->info.ch_names.size(), names.size());
    for (std::size_t c = 0; c < names.size() && c < raw->info.ch_names.size(); ++c) {
        MNE_COMPARE(raw->info.ch_names[c], names.at(c).to_std_string());
        MNE_COMPARE(raw->info.channel_type(static_cast<std::int32_t>(c)), m_oracle["ch_types"].to_array().at(c).to_std_string());
    }
    // gain 0.1 muV per A/D unit, offset 0: volts = MNE-Python's value x 1e-7
    MNE_COMPARE(m_oracle["source_ch_gain"].to_array().at(1).to_std_string(), std::string("0.1muV"));
    const double gain = 0.1e-6;
    const MatrixXd data = read_all(*raw);
    const Index step = static_cast<Index>(m_oracle["step"].to_integer());
    double error = 0.0;
    double largest = 0.0;
    for (Index c = 0; c < 2; ++c) {
        const JSONArray& first = m_oracle["first"].to_array().at(static_cast<std::size_t>(c)).to_array();
        for (std::size_t s = 0; s < first.size(); ++s) {
            error = std::max(error, std::abs(data(c, static_cast<Index>(s)) - gain * first.at(s).to_double()));
        }
        const JSONArray& every = m_oracle["every"].to_array().at(static_cast<std::size_t>(c)).to_array();
        for (std::size_t s = 0; s < every.size(); ++s) {
            error = std::max(error, std::abs(data(c, static_cast<Index>(s) * step) - gain * every.at(s).to_double()));
            largest = std::max(largest, std::abs(gain * every.at(s).to_double()));
        }
        error = std::max(error, std::abs(data.row(c).sum() - gain * m_oracle["sums"].to_array().at(static_cast<std::size_t>(c)).to_double()));
    }
    std::printf("bci2k_short.dat: %lld samples, EEG up to %.1f uV, %.1e V from MNE-Python x gain\n", static_cast<long long>(data.cols()), largest * 1e6, error);
    MNE_VERIFY(error < 1e-9);                             // the reader returns float: 1 nV, far below the 0.1 muV of an A/D unit
    MNE_VERIFY(largest > 50e-6 && largest < 200e-6);      // EEG in microvolts, not the A/D units
    MNE_VERIFY(data.row(2).cwiseAbs().maxCoeff() == 0.0); // the stimulus channel: StimulusCode is 0 in these frames
}

//=============================================================================================================

void TestIoBci2000::testSynthetic()
{
    const JSONValue& expected = m_oracle["synthetic"];
    const Expected<Raw> raw = read_raw_bci2k(data_file(expected["file"].to_std_string()));
    MNE_VERIFY2(raw.has_value(), raw ? "" : raw.error().what());
    MNE_COMPARE(static_cast<double>(raw->info.sfreq), expected["sfreq"].to_double());
    MNE_COMPARE(raw->info.ch_names, (StringList{"Fz", "Cz", "Pz", "STI 014"}));
    const MatrixXd data = read_all(*raw);
    MNE_COMPARE(static_cast<std::int64_t>(data.cols()), expected["n_times"].to_integer());
    // gains 0.5 muV, 2 muV (no unit), 1 mV; offsets 0, 10, -5
    const double gains[3] = {0.5e-6, 2e-6, 1e-3};
    const double offsets[3] = {0.0, 10.0, -5.0};
    const JSONArray& rows = expected["data"].to_array();
    double error = 0.0;
    int stimulusDiffers = 0;
    for (Index s = 0; s < data.cols(); ++s) {
        for (Index c = 0; c < 3; ++c) {
            const double mne = rows.at(static_cast<std::size_t>(c)).to_array().at(static_cast<std::size_t>(s)).to_double();
            error = std::max(error, std::abs(data(c, s) - (mne - offsets[c]) * gains[c]) / gains[c]);
        }
        stimulusDiffers += data(3, s) == rows.at(3).to_array().at(static_cast<std::size_t>(s)).to_double() && data(3, s) == expected["stimulus_code"].to_array().at(static_cast<std::size_t>(s)).to_double()
            ? 0
            : 1;
    }
    std::printf("bci2k_synthetic.dat: %.1e A/D units from MNE-Python, %d stimulus samples differ\n", error, stimulusDiffers);
    MNE_VERIFY(error < 1e-4);
    MNE_COMPARE(stimulusDiffers, 0);
    // The other states, read from the reader
    BCI2000Reader reader;
    MNE_VERIFY(reader.open(data_file(expected["file"].to_std_string())));
    MNE_COMPARE(reader.states().size(), std::size_t{3});
    const std::vector<std::int64_t> running = reader.read_state("Running", 0, 300);
    const std::vector<std::int64_t> time = reader.read_state("SourceTime", 0, 300);
    MNE_VERIFY(running.size() == 300 && time.size() == 300);
    MNE_VERIFY(running[10] == 0 && running[11] == 1 && time[7] == 7 * 37);
    MNE_VERIFY(reader.read_state("Nothing", 0, 300).empty());
}

//=============================================================================================================

void TestIoBci2000::testRefused()
{
    // Not a BCI2000 file: the oracle (JSON) renamed .dat is refused, a missing file is an Io error
    MNE_COMPARE(read_raw_bci2k(data_file("missing.dat")).error().code, ErrorCode::Io);
    MNE_COMPARE(read_raw_bci2k(data_file("bci2000_oracle.json")).error().code, ErrorCode::Format);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestIoBci2000, MNE_TEST(testRecording), MNE_TEST(testSynthetic), MNE_TEST(testRefused))
