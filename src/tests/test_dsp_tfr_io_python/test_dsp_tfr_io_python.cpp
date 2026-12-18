//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_tfr_io_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_tfrs, read_spectrum, read_csd, their writers and the epochs arrays against MNE-Python 1.13.2.
 *
 * The expected values were generated with MNE-Python 1.13.2 (data/make_tfr_oracle.py, tfr_oracle.json): the
 * AverageTFR, EpochsTFR, RawTFR, write_tfrs file, Spectrum, EpochsSpectrum and cross-spectral densities of
 * channels of the MNE sample data saved by MNE-Python, what MNE-Python reads from them (values bit for bit by
 * SHA-256, axes, the cross-spectral matrices as get_data gives them, the info with channel locations, frames, projectors and digitization points, the events) and
 * MNE-Python's average() of the epochs objects (averages.h5). The files MNE-CPP writes were read back by MNE-Python
 * (make_tfr_oracle.py --verify, mnecpp_written_oracle.json). What MNE-CPP reads or writes unchanged is compared
 * bit for bit; what it computes on the machine the test runs on (average()) within kTolerance of the largest value.
 * EpochsSpectrum::fromArray and EpochsTFR::fromArray are compared with mne.time_frequency.EpochsSpectrumArray and
 * EpochsTFRArray of the same arrays, whose expected values were generated with MNE-Python 1.13.2
 * (data/make_array_oracle.py, array_oracle.json).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/h5io_variants.h"
#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/info.h>
#include <mne/core/projection.h>
#include <mne/dsp/tfr/tfr_io.h>
#include <mne/io/hdf5/h5io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <optional>
#include <functional>
#include <format>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

const std::filesystem::path kData = TFR_TEST_DATA_DIR;

JSONDocument load(const char* name)
{
    return JSONDocument::from_json(read_text_file(kData / name).value_or(std::string()));
}

/** SHA-256 of doubles as numpy's little-endian float64 (complex: real and imaginary part of each). */
class Hash
{
public:
    void add(double value)
    {
        const auto bits = std::bit_cast<std::uint64_t>(value);
        std::array<std::byte, 8> bytes{};
        for (std::size_t i = 0; i < 8; ++i) {
            bytes[i] = static_cast<std::byte>((bits >> (8 * i)) & 0xFF);
        }
        m_sha.update(bytes);
    }

    void add(std::complex<double> value)
    {
        add(value.real());
        add(value.imag());
    }

    void add(const Eigen::MatrixXd& m)
    {
        for (Eigen::Index r = 0; r < m.rows(); ++r) {
            for (Eigen::Index c = 0; c < m.cols(); ++c) {
                add(m(r, c));
            }
        }
    }

    std::string hex() const
    {
        std::string out;
        for (const std::byte b : m_sha.digest()) {
            out += std::format("{:02x}", static_cast<unsigned>(b));
        }
        return out;
    }

private:
    SHA256 m_sha;
};

std::string sha_of(const std::vector<Eigen::MatrixXd>& channels)
{
    Hash h;
    for (const Eigen::MatrixXd& m : channels) {
        h.add(m);
    }
    return h.hex();
}

std::vector<double> doubles_of(const JSONValue& array)
{
    std::vector<double> out;
    for (const JSONValue& v : array.to_array()) {
        out.push_back(v.to_double());
    }
    return out;
}

bool same_row(const Eigen::RowVectorXd& row, const JSONValue& array)
{
    const std::vector<double> v = doubles_of(array);
    if (std::ssize(v) != row.size()) {
        return false;
    }
    for (Eigen::Index i = 0; i < row.size(); ++i) {
        if (row[i] != v[static_cast<std::size_t>(i)]) {
            return false;
        }
    }
    return true;
}

/** The info MNE-CPP holds (single precision, as FIFF) against MNE-Python's; empty if they agree. */
std::string check_info(const Info& info, const JSONObject& o)
{
    if (info.sfreq != static_cast<float>(o["sfreq"].to_double()) || info.highpass != static_cast<float>(o["highpass"].to_double()) || info.lowpass != static_cast<float>(o["lowpass"].to_double())) {
        return "sfreq, highpass or lowpass differ";
    }
    const JSONArray& names = o["ch_names"].to_array();
    const JSONArray& chs = o["chs"].to_array();
    if (std::ssize(info.chs) != std::ssize(names) || info.ch_names.size() != info.chs.size()) {
        return "the channels differ";
    }
    for (std::size_t i = 0; i < info.chs.size(); ++i) {
        const ChannelInfo& ch = info.chs[i];
        const JSONObject& c = chs[i].to_object();
        if (ch.ch_name != names[i].to_string() || ch.kind != c["kind"].to_integer() || ch.chpos.coil_type != c["coil_type"].to_integer() || ch.coord_frame != c["coord_frame"].to_integer() || ch.unit != c["unit"].to_integer() || ch.cal != static_cast<float>(c["cal"].to_double()) || ch.range != static_cast<float>(c["range"].to_double())) {
            return std::format("channel {} differs", ch.ch_name);
        }
        const std::vector<double> loc = doubles_of(c["loc"]);
        Eigen::Matrix<float, 12, 1> mine;
        mine << ch.chpos.r0, ch.chpos.ex, ch.chpos.ey, ch.chpos.ez;
        for (int k = 0; k < 12; ++k) {
            if (mine[k] != static_cast<float>(loc[static_cast<std::size_t>(k)]) && !(std::isnan(mine[k]) && std::isnan(loc[static_cast<std::size_t>(k)]))) {
                return std::format("the location of {} differs", ch.ch_name);
            }
        }
    }
    std::vector<std::string> bads;
    for (const JSONValue& b : o["bads"].to_array()) {
        bads.emplace_back(b.to_string());
    }
    if (bads != info.bads) {
        return "bads differ";
    }
    const JSONArray& projs = o["projs"].to_array();
    if (std::ssize(info.projs) != std::ssize(projs)) {
        return "the projectors differ";
    }
    for (std::size_t i = 0; i < info.projs.size(); ++i) {
        const JSONObject& p = projs[i].to_object();
        Hash h;
        h.add(info.projs[i].data.data);
        if (info.projs[i].desc != p["desc"].to_string() || info.projs[i].active != p["active"].to_bool() || info.projs[i].kind != p["kind"].to_integer() || h.hex() != p["data"].to_object()["sha256"].to_string() || std::ssize(info.projs[i].data.col_names) != std::ssize(p["col_names"].to_array())) {
            return std::format("projector {} differs", info.projs[i].desc);
        }
    }
    if (o["dev_head_t"].is_array()) {
        const std::vector<double> t = doubles_of(o["dev_head_t"]);
        for (int k = 0; k < 16; ++k) {
            if (info.dev_head_t.trans(k / 4, k % 4) != static_cast<float>(t[static_cast<std::size_t>(k)])) {
                return "dev_head_t differs";
            }
        }
    }
    const JSONArray& dig = o["dig"].to_array();
    if (std::ssize(info.dig) != std::ssize(dig)) {
        return "the digitization points differ";
    }
    for (std::size_t i = 0; i < info.dig.size(); ++i) {
        const JSONObject& d = dig[i].to_object();
        const std::vector<double> r = doubles_of(d["r"]);
        if (info.dig[i].kind != d["kind"].to_integer() || info.dig[i].ident != d["ident"].to_integer() || info.dig[i].coord_frame != d["coord_frame"].to_integer() || info.dig[i].r[0] != static_cast<float>(r[0]) || info.dig[i].r[1] != static_cast<float>(r[1]) || info.dig[i].r[2] != static_cast<float>(r[2])) {
            return std::format("digitization point {} differs", i);
        }
    }
    if (o["meas_date"].is_array()) {
        const JSONArray& date = o["meas_date"].to_array();
        if (info.meas_date[0] != date[0].to_integer() || info.meas_date[1] != date[1].to_integer()) {
            return "meas_date differs";
        }
    }
    return {};
}

template<class Epochs>
std::string check_events(const Epochs& e, const JSONObject& o)
{
    // An EpochsSpectrumArray made without events has None for its events and event_id
    if (o["events"].is_null() != (e.events.rows() == 0) || o["event_id"].is_null() != e.eventId.empty()) {
        return "the events or event_id differ in being given";
    }
    const JSONArray events = o["events"].is_null() ? JSONArray() : o["events"].to_array();
    if (e.events.size() != std::ssize(events)) {
        return "the events differ";
    }
    for (Eigen::Index i = 0; i < e.events.size(); ++i) {
        if (e.events(i / 3, i % 3) != events[static_cast<std::size_t>(i)].to_integer()) {
            return "the events differ";
        }
    }
    const JSONObject ids = o["event_id"].is_null() ? JSONObject() : o["event_id"].to_object();
    if (e.eventId.size() != ids.size()) {
        return "event_id differs";
    }
    for (const auto& [name, id] : e.eventId) {
        if (!ids.contains(name) || ids[name].to_integer() != id) {
            return "event_id differs";
        }
    }
    const JSONArray& selection = o["selection"].to_array();
    if (std::ssize(e.selection) != std::ssize(selection)) {
        return "the selection differs";
    }
    for (std::size_t i = 0; i < e.selection.size(); ++i) {
        if (e.selection[i] != selection[i].to_integer()) {
            return "the selection differs";
        }
    }
    const JSONArray& dropLog = o["drop_log"].to_array();
    if (std::ssize(e.dropLog) != std::ssize(dropLog)) {
        return "drop_log differs";
    }
    for (std::size_t i = 0; i < e.dropLog.size(); ++i) {
        const JSONArray& reasons = dropLog[i].to_array();
        if (std::ssize(e.dropLog[i]) != std::ssize(reasons) || (!reasons.empty() && e.dropLog[i].front() != reasons[0].to_string())) {
            return "drop_log differs";
        }
    }
    return {};
}

std::string check_tfr(const AverageTFR& tfr, const JSONObject& o)
{
    const char* klass = tfr.nave ? "AverageTFR" : "RawTFR";
    if (o["class"].to_string() != klass || o["method"].to_string() != tfr.method || o["data_type"].to_string() != tfr.dataType || o["inst_type_str"].to_string() != tfr.instType || o["sfreq"].to_double() != tfr.sfreq) {
        return std::format("{} {} {} {} {} differ", klass, tfr.method, tfr.dataType, tfr.instType, tfr.sfreq);
    }
    if (tfr.nave && (o["nave"].to_integer() != *tfr.nave || o["comment"].to_string() != tfr.comment)) {
        return "nave or comment differ";
    }
    if (o["data"].to_object()["sha256"].to_string() != sha_of(tfr.tfrData) || !same_row(tfr.vecFreqs, o["freqs"]) || !same_row(tfr.vecTimes, o["times"])) {
        return "the power, frequencies or times differ";
    }
    return tfr.info == nullptr ? "no info" : check_info(*tfr.info, o["info"].to_object());
}

std::string check_tfr(const EpochsTFR& tfr, const JSONObject& o)
{
    std::vector<Eigen::MatrixXd> all;
    for (const auto& epoch : tfr.epochData) {
        all.insert(all.end(), epoch.begin(), epoch.end());
    }
    if ((o["class"].to_string() != "EpochsTFR" && o["class"].to_string() != "EpochsTFRArray") || o["method"].to_string() != tfr.method || o["data_type"].to_string() != tfr.dataType || o["sfreq"].to_double() != tfr.sfreq) {
        return "class, method, data_type or sfreq differ";
    }
    if (o["data"].to_object()["sha256"].to_string() != sha_of(all) || !same_row(tfr.vecFreqs, o["freqs"]) || !same_row(tfr.vecTimes, o["times"])) {
        return "the power, frequencies or times differ";
    }
    const std::string events = check_events(tfr, o);
    if (!events.empty()) {
        return events;
    }
    // MNE-CPP's average() is MNE-Python's
    const AverageTFR avg = tfr.average();
    const JSONObject& a = o["average"].to_object();
    // Its values are compared with MNE-Python's within kTolerance (computed here, see averagesAreMNEPythons)
    if (avg.tfrData.empty() || *avg.nave != a["nave"].to_integer() || avg.dataType != a["data_type"].to_string() || avg.comment != a["comment"].to_string()) {
        return "average() differs from MNE-Python's";
    }
    return tfr.info == nullptr ? "no info" : check_info(*tfr.info, o["info"].to_object());
}

std::string check_spectrum(const Spectrum& s, const JSONObject& o)
{
    Hash h;
    h.add(s.matPsd);
    if (o["class"].to_string() != "Spectrum" || o["method"].to_string() != s.method || o["data_type"].to_string() != s.dataType || o["inst_type_str"].to_string() != s.instType || o["sfreq"].to_double() != s.sfreq) {
        return "class, method, data_type, inst_type_str or sfreq differ";
    }
    if (o["nave"].is_null() != !s.nave.has_value() || (s.nave && o["nave"].to_integer() != *s.nave)) {
        return "nave differs";
    }
    if (h.hex() != o["data"].to_object()["sha256"].to_string() || !same_row(s.vecFreqs, o["freqs"])) {
        return "the PSD or frequencies differ";
    }
    return s.info == nullptr ? "no info" : check_info(*s.info, o["info"].to_object());
}

std::string check_spectrum(const EpochsSpectrum& s, const JSONObject& o)
{
    if (o["class"].to_string() != "EpochsSpectrum" || o["method"].to_string() != s.method || o["data_type"].to_string() != s.dataType || o["inst_type_str"].to_string() != s.instType || o["sfreq"].to_double() != s.sfreq) {
        return "class, method, data_type, inst_type_str or sfreq differ";
    }
    if (sha_of(s.epochPsd) != o["data"].to_object()["sha256"].to_string() || !same_row(s.vecFreqs, o["freqs"])) {
        return "the PSD or frequencies differ";
    }
    const std::string events = check_events(s, o);
    if (!events.empty()) {
        return events;
    }
    const Spectrum avg = s.average();
    const JSONObject& a = o["average"].to_object();
    if (avg.matPsd.rows() != s.epochPsd.front().rows() || *avg.nave != a["nave"].to_integer() || avg.dataType != a["data_type"].to_string()) {
        return "average() differs from MNE-Python's";
    }
    return s.info == nullptr ? "no info" : check_info(*s.info, o["info"].to_object());
}

std::string check_csd(const CrossSpectralDensity& csd, const JSONObject& o)
{
    // The Hermitian matrix of each frequency, as MNE-Python's get_data
    Hash h;
    const auto n = static_cast<Eigen::Index>(csd.chNames.size());
    for (const Eigen::MatrixXcd& m : csd.csdByFreq) {
        for (Eigen::Index i = 0; i < n; ++i) {
            for (Eigen::Index j = 0; j < n; ++j) {
                h.add(m(i, j));
            }
        }
    }
    if (h.hex() != o["matrices"].to_object()["sha256"].to_string()) {
        return "the cross-spectral matrices differ";
    }
    const JSONArray& names = o["ch_names"].to_array();
    const JSONArray& freqs = o["frequencies"].to_array();
    if (std::ssize(csd.chNames) != std::ssize(names) || std::ssize(freqs) != csd.vecFreqs.size() || csd.nFft != o["n_fft"].to_integer()) {
        return "channels, frequencies or n_fft differ";
    }
    for (std::size_t f = 0; f < freqs.size(); ++f) {
        if (freqs[f].is_array()) {
            if (csd.frequencyBins.size() != freqs.size() || csd.frequencyBins[f] != doubles_of(freqs[f])) {
                return "the frequency bins differ";
            }
        } else if (!csd.frequencyBins.empty() || csd.vecFreqs[static_cast<Eigen::Index>(f)] != freqs[f].to_double()) {
            return "the frequencies differ";
        }
    }
    if (csd.tmin.value_or(NAN) != o["tmin"].to_double(NAN) || csd.tmax.value_or(NAN) != o["tmax"].to_double(NAN)) {
        if (!(o["tmin"].is_null() && !csd.tmin) || !(o["tmax"].is_null() && !csd.tmax)) {
            return "tmin or tmax differ";
        }
    }
    return {};
}

/** Checks an object read from a file (or a list of them) against an oracle entry. */
/** Values MNE-CPP computes on the machine it runs on agree with MNE-Python's to this share of the largest one. */
constexpr double kTolerance = 1e-12;

/** @return The largest difference relative to the largest magnitude of @p expected. */
double relative_error(const Eigen::MatrixXd& got, const Eigen::MatrixXd& expected)
{
    if (got.rows() != expected.rows() || got.cols() != expected.cols() || expected.size() == 0) {
        return INFINITY;
    }
    return (got - expected).cwiseAbs().maxCoeff() / expected.cwiseAbs().maxCoeff();
}

/** @return The TFR as channels x (freqs * times), as numpy's reshape of MNE-Python's data. */
Eigen::MatrixXd flattened(const std::vector<Eigen::MatrixXd>& channels)
{
    if (channels.empty()) {
        return {};
    }
    const Eigen::Index freqs = channels.front().rows();
    const Eigen::Index times = channels.front().cols();
    Eigen::MatrixXd out(std::ssize(channels), freqs * times);
    for (std::size_t c = 0; c < channels.size(); ++c) {
        for (Eigen::Index f = 0; f < freqs; ++f) {
            for (Eigen::Index t = 0; t < times; ++t) {
                out(static_cast<Eigen::Index>(c), f * times + t) = channels[c](f, t);
            }
        }
    }
    return out;
}

/** @return The values of a TFR or spectrum file (the first object), as flattened() lays them out. */
Eigen::MatrixXd values_of(const std::filesystem::path& path)
{
    if (utf8_from_path(path.filename()).ends_with("-tfr.h5")) {
        return flattened(std::get<AverageTFR>(read_tfrs(path).value().front()).tfrData);
    }
    return std::visit(
        [](const auto& spectrum) -> Eigen::MatrixXd {
            if constexpr (std::is_same_v<std::decay_t<decltype(spectrum)>, Spectrum>) {
                return spectrum.matPsd;
            } else {
                return {};
            }
        },
        read_spectrum(path).value());
}

std::string check_file(const std::filesystem::path& path, const JSONValue& o)
{
    const std::string name = utf8_from_path(path.filename());
    if (name.ends_with("-tfr.h5")) {
        const std::vector<TFR> tfrs = read_tfrs(path).value();
        const JSONArray entries = o.is_array() ? o.to_array() : JSONArray{o};
        if (tfrs.size() != entries.size()) {
            return "the number of TFRs differs";
        }
        for (std::size_t i = 0; i < tfrs.size(); ++i) {
            const std::string diff = std::visit([&](const auto& tfr) { return check_tfr(tfr, entries[i].to_object()); }, tfrs[i]);
            if (!diff.empty()) {
                return diff;
            }
        }
        return {};
    }
    if (name.find("spectrum") != std::string::npos) {
        return std::visit([&](const auto& s) { return check_spectrum(s, o.to_object()); }, read_spectrum(path).value());
    }
    return check_csd(read_csd(path).value(), o.to_object());
}

/** EpochsSpectrum::fromArray and EpochsTFR::fromArray of the closed forms of make_array_oracle.py. */
struct Arrays
{
    EpochsSpectrum spectrum;
    EpochsTFR tfr;
    EpochsTFR selected;
};

Arrays arrays_as_make_array_oracle()
{
    const std::shared_ptr<const Info> info = std::get<EpochsSpectrum>(read_spectrum(kData / "epochs-spectrum.h5").value()).info;
    std::vector<Eigen::MatrixXd> spectra(4, Eigen::MatrixXd(5, 6));
    Eigen::RowVectorXd freqs(6);
    for (int f = 0; f < 6; ++f) {
        freqs[f] = 2.0 * (f + 1);
        for (int e = 0; e < 4; ++e) {
            for (int c = 0; c < 5; ++c) {
                spectra[static_cast<std::size_t>(e)](c, f) = (1.0 + e + 2.0 * c) / (1.0 + f) * 1e-24;
            }
        }
    }
    std::vector<std::vector<Eigen::MatrixXd>> power(3, std::vector<Eigen::MatrixXd>(5, Eigen::MatrixXd(4, 7)));
    Eigen::RowVectorXd times(7);
    Eigen::RowVectorXd tfrFreqs(4);
    for (int t = 0; t < 7; ++t) {
        times[t] = static_cast<double>(t - 2) * 0.01;
    }
    for (int f = 0; f < 4; ++f) {
        tfrFreqs[f] = 3.0 * (f + 2);
    }
    for (std::size_t e = 0; e < 3; ++e) {
        for (std::size_t c = 0; c < 5; ++c) {
            for (int f = 0; f < 4; ++f) {
                for (int t = 0; t < 7; ++t) {
                    power[e][c](f, t) = (1.0 + static_cast<double>(e) + 2.0 * static_cast<double>(c) + 3.0 * f) / (1.0 + t) * 1e-22;
                }
            }
        }
    }
    Eigen::Matrix<std::int64_t, Eigen::Dynamic, 3> events(3, 3);
    events << 100, 0, 1, 250, 0, 3, 400, 0, 1;
    return {EpochsSpectrum::fromArray(spectra, info, freqs).value(), EpochsTFR::fromArray(info, power, times, tfrFreqs).value(), EpochsTFR::fromArray(info, power, times, tfrFreqs, events, {}, {1, 2, 4}).value()};
}

/** @return A JSON array of arrays of numbers as a matrix. */
Eigen::MatrixXd matrix_of(const JSONValue& value)
{
    const JSONArray rows = value.to_array();
    Eigen::MatrixXd out(std::ssize(rows), rows.empty() ? 0 : std::ssize(rows.first().to_array()));
    for (Eigen::Index r = 0; r < out.rows(); ++r) {
        const std::vector<double> row = doubles_of(rows[static_cast<std::size_t>(r)]);
        for (Eigen::Index c = 0; c < out.cols(); ++c) {
            out(r, c) = row[static_cast<std::size_t>(c)];
        }
    }
    return out;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestDspTfrIOPython
 *
 * @brief Tests MNE-CPP's TFR, spectrum and CSD files against MNE-Python.
 */
class TestDspTfrIOPython
{
public:
    void readsMNEPythonFiles();
    void writesFilesMNEPythonReads();
    void refusesOtherFiles();
    void refusesDamagedObjects();
    void buildsArraysAsMNEPython();
    void refusesArraysThatDoNotFit();
};

//=============================================================================================================

void TestDspTfrIOPython::readsMNEPythonFiles()
{
    try {
        const JSONDocument oracle = load("tfr_oracle.json");
        const JSONObject& files = oracle.object()["files"].to_object();
        MNE_COMPARE(files.size(), std::size_t{8});
        for (const auto& member : files) {
            const std::string diff = check_file(kData / member.key(), member.value());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
        }
        const std::vector<TFR> conditions = read_tfrs(kData / "conditions-tfr.h5").value();
        MNE_COMPARE(std::get<AverageTFR>(conditions[1]).comment, std::string("visual"));
        // average() of the epochs, computed here, is MNE-Python's
        const H5ioValue averages = read_h5io(kData / "averages.h5", "h5io").value();
        const EpochsTFR epochs = std::get<EpochsTFR>(read_tfrs(kData / "epochs-tfr.h5").value().front());
        const EpochsSpectrum spectra = std::get<EpochsSpectrum>(read_spectrum(kData / "epochs-spectrum.h5").value());
        const double tfrError = relative_error(flattened(epochs.average().tfrData), averages.find("epochs-tfr")->toMatrix().value());
        const double psdError = relative_error(spectra.average().matPsd, averages.find("epochs-spectrum")->toMatrix().value());
        MNE_VERIFY2(tfrError <= kTolerance && psdError <= kTolerance, std::format("average() differs by {:.3g} (TFR) and {:.3g} (spectrum)", tfrError, psdError).c_str());
        std::printf("MNE-Python's TFRs, spectra and CSDs: values, axes, info and events identical; average() within %.3g and %.3g\n", tfrError, psdError);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestDspTfrIOPython::writesFilesMNEPythonReads()
{
    try {
        const TemporaryDirectory dir("test_dsp_tfr_io_python");
        const char* fixtures = std::getenv("MNE_CPP_TFR_FIXTURE_DIR");
        const std::filesystem::path out = fixtures != nullptr ? std::filesystem::path(fixtures) : dir.path();
        const AverageTFR average = std::get<AverageTFR>(read_tfrs(kData / "average-tfr.h5").value().front());
        const EpochsTFR epochs = std::get<EpochsTFR>(read_tfrs(kData / "epochs-tfr.h5").value().front());
        const AverageTFR raw = std::get<AverageTFR>(read_tfrs(kData / "raw-tfr.h5").value().front());
        std::vector<AverageTFR> conditions;
        const std::vector<TFR> read = read_tfrs(kData / "conditions-tfr.h5").value();
        for (const TFR& tfr : read) {
            conditions.push_back(std::get<AverageTFR>(tfr));
        }
        const auto rawSpectrum = std::get<Spectrum>(read_spectrum(kData / "raw-spectrum.h5").value());
        const auto epochsSpectrum = std::get<EpochsSpectrum>(read_spectrum(kData / "epochs-spectrum.h5").value());
        MNE_VERIFY(write_tfr(out / "mnecpp_average-tfr.h5", average).has_value());
        MNE_VERIFY(write_tfr(out / "mnecpp_epochs-tfr.h5", epochs).has_value());
        MNE_VERIFY(write_tfr(out / "mnecpp_epochs_average-tfr.h5", epochs.average()).has_value());
        MNE_VERIFY(write_tfr(out / "mnecpp_raw-tfr.h5", raw).has_value());
        MNE_VERIFY(write_tfrs(out / "mnecpp_conditions-tfr.h5", conditions).has_value());
        MNE_VERIFY(write_spectrum(out / "mnecpp_raw-spectrum.h5", rawSpectrum).has_value());
        MNE_VERIFY(write_spectrum(out / "mnecpp_epochs-spectrum.h5", epochsSpectrum).has_value());
        MNE_VERIFY(write_spectrum(out / "mnecpp_epochs_average-spectrum.h5", epochsSpectrum.average()).has_value());
        MNE_VERIFY(write_csd(out / "mnecpp_csd.h5", read_csd(kData / "csd.h5").value()).has_value());
        MNE_VERIFY(write_csd(out / "mnecpp_csd_binned.h5", read_csd(kData / "csd_binned.h5").value()).has_value());
        const Arrays arrays = arrays_as_make_array_oracle();
        MNE_VERIFY(write_spectrum(out / "mnecpp_epochs_array-spectrum.h5", arrays.spectrum).has_value());
        MNE_VERIFY(write_tfr(out / "mnecpp_epochs_array-tfr.h5", arrays.tfr).has_value());

        // MNE-CPP still writes the committed files, MNE-Python read from them what MNE-CPP holds, and MNE-CPP
        // reads them back
        const JSONDocument written = load("mnecpp_written_oracle.json");
        const JSONObject& files = written.object()["files"].to_object();
        MNE_COMPARE(files.size(), std::size_t{12});
        for (const auto& member : files) {
            const std::string& name = member.key();
            // The averages are computed here, so they may differ in the last bits between machines: the committed
            // file is MNE-Python's oracle and the one written here agrees with it by value
            if (name.contains("_average-")) {
                const double error = relative_error(values_of(out / name), values_of(kData / name));
                MNE_VERIFY2(error <= kTolerance, std::format("{}: differs from the committed file by {:.3g}", name, error).c_str());
            } else {
                MNE_VERIFY2(read_file_bytes(out / name).value() == read_file_bytes(kData / name).value(), (name + ": the bytes changed; rerun make_tfr_oracle.py --verify").c_str());
            }
            const std::string diff = check_file(kData / name, member.value());
            MNE_VERIFY2(diff.empty(), (name + ": " + diff).c_str());
        }
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestDspTfrIOPython::refusesOtherFiles()
{
    try {
        const auto spectrumAsTfr = read_tfrs(kData / "raw-spectrum.h5");
        MNE_VERIFY(!spectrumAsTfr && spectrumAsTfr.error().code == ErrorCode::Format);
        const auto tfrAsCsd = read_csd(kData / "average-tfr.h5");
        MNE_VERIFY(!tfrAsCsd && tfrAsCsd.error().code == ErrorCode::NotFound);
        const auto missing = read_spectrum(kData / "absent.h5");
        MNE_VERIFY(!missing && missing.error().code == ErrorCode::Io);
        const TemporaryDirectory dir("test_dsp_tfr_io_python");
        AverageTFR noInfo;
        const auto refused = write_tfr(dir.file_path("noinfo-tfr.h5"), noInfo);
        MNE_VERIFY(!refused && refused.error().code == ErrorCode::InvalidArgument);
        CrossSpectralDensity csd = read_csd(kData / "csd.h5").value();
        csd.chNames.pop_back();
        const auto names = write_csd(dir.file_path("csd.h5"), csd);
        MNE_VERIFY(!names && names.error().code == ErrorCode::InvalidArgument);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestDspTfrIOPython::refusesDamagedObjects()
{
    using mne::test::h5io_variant;
    using mne::test::h5io_without;
    const TemporaryDirectory dir("test_dsp_tfr_io_python");
    int count = 0;
    // MNE-Python's files with one thing changed, as h5io would have written the changed object
    const auto variant = [&](const std::string& source, std::string_view title, const std::function<void(H5ioValue&)>& change) {
        return h5io_variant(kData / source, title, dir.file_path(std::format("variant{}.h5", count++)), change);
    };
    const auto code = [](const auto& read) -> std::optional<ErrorCode> {
        return read ? std::nullopt : std::optional<ErrorCode>(read.error().code);
    };
    const auto set = [](std::string key, H5ioValue value) {
        return [k = std::move(key), v = std::move(value)](H5ioValue& state) {
            state.insert(k, v);
        };
    };
    const auto drop = [](std::string key) {
        return [k = std::move(key)](H5ioValue& state) {
            state = h5io_without(state, k);
        };
    };
    const auto replace = [](H5ioValue value) {
        return [v = std::move(value)](H5ioValue& state) {
            state = v;
        };
    };
    const H5ioValue strings = H5ioValue::array(HDF5Value::fromStrings({"a"}, {1}));
    H5ioValue notTuples = H5ioValue::list();
    notTuples.append(H5ioValue::integer(1));
    // TFRs
    MNE_COMPARE(code(read_tfrs(variant("average-tfr.h5", "mnepython", drop("data")))), ErrorCode::Format);
    MNE_COMPARE(code(read_tfrs(variant("average-tfr.h5", "mnepython", set("data", H5ioValue::array(HDF5Value::fromComplex({{1.0, 2.0}}, {1})))))), ErrorCode::Unsupported);
    MNE_COMPARE(code(read_tfrs(variant("average-tfr.h5", "mnepython", set("data", strings)))), ErrorCode::Format);
    MNE_COMPARE(code(read_tfrs(variant("average-tfr.h5", "mnepython", drop("info")))), ErrorCode::Format);
    MNE_COMPARE(code(read_tfrs(variant("average-tfr.h5", "mnepython", set("info", H5ioValue::integer(1))))), ErrorCode::Format);
    MNE_COMPARE(code(read_tfrs(variant("average-tfr.h5", "mnepython", set("data", H5ioValue::array(HDF5Value::fromFloats({1}, {1, 1, 1, 1, 1})))))), ErrorCode::Unsupported);
    MNE_COMPARE(code(read_tfrs(variant("average-tfr.h5", "mnepython", replace(H5ioValue::integer(3))))), ErrorCode::Format);
    MNE_COMPARE(code(read_tfrs(variant("average-tfr.h5", "mnepython", replace(notTuples)))), ErrorCode::Format);
    // An entry of write_tfrs without inst_type_str is an Evoked TFR, as read_tfrs takes it
    const auto older = read_tfrs(variant("conditions-tfr.h5", "mnepython", [](H5ioValue& list) {
        H5ioValue out = H5ioValue::list();
        for (const H5ioValue& entry : list.elements()) {
            H5ioValue pair = H5ioValue::tuple();
            pair.append(entry.elements()[0]);
            pair.append(h5io_without(entry.elements()[1], "inst_type_str"));
            out.append(std::move(pair));
        }
        list = std::move(out);
    }));
    MNE_VERIFY(older && std::get<AverageTFR>(older->front()).instType == "Evoked");
    // Spectra
    H5ioValue tapers = H5ioValue::tuple();
    for (const char* dim : {"taper", "channel", "freq"}) {
        tapers.append(H5ioValue::string(dim));
    }
    MNE_COMPARE(code(read_spectrum(variant("raw-spectrum.h5", "mnepython", replace(H5ioValue::integer(3))))), ErrorCode::Format);
    MNE_COMPARE(code(read_spectrum(variant("raw-spectrum.h5", "mnepython", drop("data")))), ErrorCode::Format);
    MNE_COMPARE(code(read_spectrum(variant("raw-spectrum.h5", "mnepython", drop("info")))), ErrorCode::Format);
    MNE_COMPARE(code(read_spectrum(variant("raw-spectrum.h5", "mnepython", set("dims", tapers)))), ErrorCode::Unsupported);
    MNE_COMPARE(code(read_spectrum(variant("raw-spectrum.h5", "mnepython", set("freqs", H5ioValue::vector(Eigen::VectorXd::Zero(3)))))), ErrorCode::Format);
    // Cross-spectral densities: the upper triangles of 4 channels at 2 frequencies, real ones too
    MNE_COMPARE(code(read_csd(variant("csd.h5", "conpy", replace(H5ioValue::integer(3))))), ErrorCode::Format);
    MNE_COMPARE(code(read_csd(variant("csd.h5", "conpy", drop("ch_names")))), ErrorCode::Format);
    MNE_COMPARE(code(read_csd(variant("csd.h5", "conpy", set("data", H5ioValue::array(HDF5Value::fromFloats({1}, {1})))))), ErrorCode::Format);
    MNE_COMPARE(code(read_csd(variant("csd.h5", "conpy", set("data", H5ioValue::array(HDF5Value::fromStrings(std::vector<std::string>(20, "a"), {10, 2})))))), ErrorCode::Format);
    MNE_COMPARE(code(read_csd(variant("csd.h5", "conpy", set("frequencies", H5ioValue::vector(Eigen::VectorXd::Ones(3)))))), ErrorCode::Format);
    const auto real = read_csd(variant("csd.h5", "conpy", set("data", H5ioValue::array(HDF5Value::fromFloats(std::vector<double>(20, 2.0), {10, 2})))));
    MNE_VERIFY(real && real->csdByFreq.size() == 2 && real->csdByFreq[1](3, 0) == std::complex<double>(2.0, 0.0));

    // Objects the writers refuse: power, spectra and matrices that do not match their axes
    const AverageTFR average = std::get<AverageTFR>(read_tfrs(kData / "average-tfr.h5").value().front());
    AverageTFR wrongShape = average;
    wrongShape.tfrData.front() = Eigen::MatrixXd::Zero(1, 1);
    MNE_COMPARE(code(write_tfr(dir.file_path("shape-tfr.h5"), wrongShape)), ErrorCode::InvalidArgument);
    const EpochsTFR epochs = std::get<EpochsTFR>(read_tfrs(kData / "epochs-tfr.h5").value().front());
    EpochsTFR noInfo = epochs;
    noInfo.info.reset();
    MNE_COMPARE(code(write_tfr(dir.file_path("noinfo-tfr.h5"), noInfo)), ErrorCode::InvalidArgument);
    EpochsTFR ragged = epochs;
    ragged.epochData.back().pop_back();
    MNE_COMPARE(code(write_tfr(dir.file_path("ragged-tfr.h5"), ragged)), ErrorCode::InvalidArgument);
    EpochsTFR wrongEpoch = epochs;
    wrongEpoch.epochData.back().front() = Eigen::MatrixXd::Zero(1, 1);
    MNE_COMPARE(code(write_tfr(dir.file_path("epoch-tfr.h5"), wrongEpoch)), ErrorCode::InvalidArgument);
    Spectrum spectrum = std::get<Spectrum>(read_spectrum(kData / "raw-spectrum.h5").value());
    Spectrum spectrumNoInfo = spectrum;
    spectrumNoInfo.info.reset();
    MNE_COMPARE(code(write_spectrum(dir.file_path("noinfo-spectrum.h5"), spectrumNoInfo)), ErrorCode::InvalidArgument);
    spectrum.vecFreqs = Eigen::RowVectorXd::Zero(2);
    MNE_COMPARE(code(write_spectrum(dir.file_path("freqs-spectrum.h5"), spectrum)), ErrorCode::InvalidArgument);
    EpochsSpectrum epochSpectra = std::get<EpochsSpectrum>(read_spectrum(kData / "epochs-spectrum.h5").value());
    EpochsSpectrum epochSpectraNoInfo = epochSpectra;
    epochSpectraNoInfo.info.reset();
    MNE_COMPARE(code(write_spectrum(dir.file_path("noinfo-epochs-spectrum.h5"), epochSpectraNoInfo)), ErrorCode::InvalidArgument);
    epochSpectra.epochPsd.back() = Eigen::MatrixXd::Zero(1, 1);
    MNE_COMPARE(code(write_spectrum(dir.file_path("ragged-spectrum.h5"), epochSpectra)), ErrorCode::InvalidArgument);
    CrossSpectralDensity csd = read_csd(kData / "csd.h5").value();
    csd.vecFreqs = Eigen::RowVectorXd::Zero(5);
    MNE_COMPARE(code(write_csd(dir.file_path("freqs-csd.h5"), csd)), ErrorCode::InvalidArgument);
}

//=============================================================================================================

void TestDspTfrIOPython::buildsArraysAsMNEPython()
{
    try {
        // The expected values were generated with MNE-Python 1.13.2 (data/make_array_oracle.py, array_oracle.json):
        // mne.time_frequency.EpochsSpectrumArray and EpochsTFRArray of closed-form arrays on the info of five sample
        // channels, with MNE-Python's defaults for what is not given (no events for the spectra; events every
        // n_times samples, event ids, selection and drop log for the power) and their average(). fromArray() holds
        // the same values, axes, events and descriptions; MNE-CPP reads MNE-Python's files of them as the same; the
        // averages, computed here, agree within kTolerance of the largest value.
        const JSONDocument oracle = load("array_oracle.json");
        const JSONObject& files = oracle.object()["files"].to_object();
        const JSONObject& selection = oracle.object()["selection"].to_object();
        const Arrays arrays = arrays_as_make_array_oracle();
        const JSONObject& spectrum = files["epochs_array-spectrum.h5"].to_object();
        const JSONObject& tfr = files["epochs_array-tfr.h5"].to_object();
        std::string diff = check_spectrum(arrays.spectrum, spectrum);
        MNE_VERIFY2(diff.empty(), ("EpochsSpectrum::fromArray: " + diff).c_str());
        diff = check_tfr(arrays.tfr, tfr);
        MNE_VERIFY2(diff.empty(), ("EpochsTFR::fromArray: " + diff).c_str());
        diff = check_tfr(arrays.selected, selection);
        MNE_VERIFY2(diff.empty(), ("EpochsTFR::fromArray with events and selection: " + diff).c_str());
        for (const auto& member : files) {
            diff = check_file(kData / member.key(), member.value());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
        }
        MNE_COMPARE(std::get<EpochsSpectrum>(read_spectrum(kData / "epochs_array-spectrum.h5").value()).instType, std::string("Array"));

        const Spectrum average = arrays.spectrum.average();
        const JSONObject& a = spectrum["average"].to_object();
        MNE_COMPARE(average.instType, a["inst_type_str"].to_string());
        const double psdError = relative_error(average.matPsd, matrix_of(a["values"]));
        double tfrError = 0.0;
        for (const auto& [made, o] : {std::pair{&arrays.tfr, &tfr}, std::pair{&arrays.selected, &selection}}) {
            const AverageTFR avg = made->average();
            const JSONObject& expected = (*o)["average"].to_object();
            MNE_COMPARE(avg.instType, expected["inst_type_str"].to_string());
            MNE_COMPARE(avg.comment, expected["comment"].to_string());
            tfrError = std::max(tfrError, relative_error(flattened(avg.tfrData), matrix_of(expected["values"])));
        }
        MNE_VERIFY2(psdError <= kTolerance && tfrError <= kTolerance, std::format("average() differs by {:.3g} (spectra) and {:.3g} (power)", psdError, tfrError).c_str());
        std::printf("EpochsSpectrumArray and EpochsTFRArray: values, axes, events and descriptions identical; average() within %.3g and %.3g\n", psdError, tfrError);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestDspTfrIOPython::refusesArraysThatDoNotFit()
{
    const Arrays arrays = arrays_as_make_array_oracle();
    const auto code = [](const auto& made) -> std::optional<ErrorCode> {
        return made ? std::nullopt : std::optional<ErrorCode>(made.error().code);
    };
    const EpochsSpectrum& s = arrays.spectrum;
    const EpochsTFR& t = arrays.tfr;
    MNE_COMPARE(code(EpochsSpectrum::fromArray(s.epochPsd, nullptr, s.vecFreqs)), ErrorCode::InvalidArgument);
    MNE_COMPARE(code(EpochsSpectrum::fromArray(s.epochPsd, s.info, s.vecFreqs.head(5))), ErrorCode::InvalidArgument);
    std::vector<Eigen::MatrixXd> fewerChannels = s.epochPsd;
    fewerChannels.back() = fewerChannels.back().topRows(4).eval();
    MNE_COMPARE(code(EpochsSpectrum::fromArray(fewerChannels, s.info, s.vecFreqs)), ErrorCode::InvalidArgument);
    MNE_COMPARE(code(EpochsSpectrum::fromArray(s.epochPsd, s.info, s.vecFreqs, t.events)), ErrorCode::InvalidArgument);
    MNE_COMPARE(code(EpochsTFR::fromArray(nullptr, t.epochData, t.vecTimes, t.vecFreqs)), ErrorCode::InvalidArgument);
    MNE_COMPARE(code(EpochsTFR::fromArray(t.info, t.epochData, t.vecTimes.head(6), t.vecFreqs)), ErrorCode::InvalidArgument);
    std::vector<std::vector<Eigen::MatrixXd>> missingChannel = t.epochData;
    missingChannel[1].pop_back();
    MNE_COMPARE(code(EpochsTFR::fromArray(t.info, missingChannel, t.vecTimes, t.vecFreqs)), ErrorCode::InvalidArgument);
    MNE_COMPARE(code(EpochsTFR::fromArray(t.info, t.epochData, t.vecTimes, t.vecFreqs, t.events.topRows(2))), ErrorCode::InvalidArgument);
    MNE_COMPARE(code(EpochsTFR::fromArray(t.info, t.epochData, t.vecTimes, t.vecFreqs, {}, {}, {0, 1})), ErrorCode::InvalidArgument);
    // Given event ids and drop log are kept as they are
    const EpochsTFR named = EpochsTFR::fromArray(t.info, t.epochData, t.vecTimes, t.vecFreqs, {}, {{"tone", 1}}, {}, {{}, {}, {}}).value();
    MNE_COMPARE(named.eventId.front().first, std::string("tone"));
    MNE_COMPARE(named.dropLog.size(), std::size_t{3});
}

//=============================================================================================================

MNE_TEST_MAIN(TestDspTfrIOPython, MNE_TEST(readsMNEPythonFiles), MNE_TEST(writesFilesMNEPythonReads), MNE_TEST(refusesOtherFiles), MNE_TEST(refusesDamagedObjects), MNE_TEST(buildsArraysAsMNEPython), MNE_TEST(refusesArraysThatDoNotFit))
