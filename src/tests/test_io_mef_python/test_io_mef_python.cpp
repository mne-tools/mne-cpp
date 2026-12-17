//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_mef_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_raw_mef against MNE-Python 1.13.2 with pymef 1.4.8, and AES-128 against FIPS 197.
 *
 * The expected values were generated with MNE-Python 1.13.2 and pymef 1.4.8 (data/make_mef_oracle.py,
 * mef_oracle.json): what pymef decodes from the RED blocks of each channel (the native samples, compared exactly),
 * and what mne.io.read_raw_mef makes of them (channels, cal, meas_date, utc_offset, description, subject, the data by
 * SHA-256 and the records as annotations). The committed sessions are written by pymef's writer; MNE-Python's
 * testing session (OpenNeuro ds006392) is read where MNE's testing data is (MNE_DATA, ~/mne_data).
 *
 * MNE-Python behaviour not implemented here (the oracle holds both values): a negative units conversion factor
 * inverts the values (MEF 3 specification) where MNE-Python takes it for missing; records after a time
 * discontinuity are placed at their sample where MNE-Python counts the gap as data. pymef 1.4.8 cannot read a
 * session with its level 1 password (its library puts the level 1 key into the slot of level 2); MNE-CPP reads the
 * level 1 parts, checked against the same session read with its level 2 password.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/io/mef/aes128_p.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/io/mef/mef_reader.h>
#include <mne/io/raw_reader.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

const std::filesystem::path kData = MEF_TEST_DATA_DIR;

const JSONDocument& oracle()
{
    static const JSONDocument doc = JSONDocument::from_json(read_text_file(kData / "mef_oracle.json").value_or(std::string()));
    return doc;
}

/** The testing session of MNE-Python (MNE_DATA or ~/mne_data), or an empty path. */
std::filesystem::path testing_session()
{
    std::vector<std::filesystem::path> roots;
    if (const char* env = std::getenv("MNE_DATA"); env != nullptr && *env != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        roots.emplace_back(env);
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        roots.emplace_back(std::filesystem::path(home) / "mne_data");
    }
    for (const auto& root : roots) {
        const auto session = root / "MNE-testing-data" / "MEF" / "sub-ieegModulator_ses-ieeg01_task-photicstim_run-01_ieeg.mefd";
        if (std::filesystem::is_directory(session)) {
            return session;
        }
    }
    return {};
}

std::string sha_of(const std::vector<double>& values)
{
    SHA256 sha;
    for (const double v : values) {
        const auto bits = std::bit_cast<std::uint64_t>(v);
        std::array<std::byte, 8> bytes{};
        for (std::size_t i = 0; i < 8; ++i) {
            bytes[i] = static_cast<std::byte>((bits >> (8 * i)) & 0xFF);
        }
        sha.update(bytes);
    }
    return to_hex(sha.digest());
}

bool same(double mine, const JSONValue& expected)
{
    return expected.is_null() ? std::isnan(mine) : mine == expected.to_double();
}

std::int64_t meas_date_us(const Info& info)
{
    return static_cast<std::int64_t>(info.meas_date[0]) * 1000000 + info.meas_date[1];
}

/** The annotations against the oracle's. */
std::string check_annotations(const Annotations& annotations, const JSONArray& expected)
{
    if (annotations.size() != expected.size()) {
        return std::format("{} annotations instead of {}", annotations.size(), expected.size());
    }
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const Annotation& a = annotations[i];
        const JSONObject& e = expected[i].to_object();
        std::vector<std::string> names;
        for (const JSONValue& n : e["ch_names"].to_array()) {
            names.emplace_back(n.to_string());
        }
        if (a.onset != e["onset"].to_double() || a.duration != e["duration"].to_double() || a.description != e["description"].to_string() || a.ch_names != names) {
            return std::format("annotation {} differs: {} {} {}", i, a.onset, a.duration, a.description);
        }
    }
    return {};
}

/** A session read with a password against an oracle entry. */
std::string check_session(const std::filesystem::path& path, const JSONObject& o, bool nativeValues)
{
    auto raw = read_raw_mef(path, o["password"].to_string());
    if (!raw) {
        return raw.error().what();
    }
    MEFReader reader;
    if (auto loaded = reader.load(path, o["password"].to_string()); !loaded) {
        return loaded.error().what();
    }
    const Info& info = raw->info;
    const JSONArray& names = o["ch_names"].to_array();
    if (info.chs.size() != names.size() || info.sfreq != static_cast<float>(o["sfreq"].to_double()) || raw->last_samp + 1 != o["n_times"].to_integer()) {
        return "the channels, sfreq or number of samples differ";
    }
    for (std::size_t i = 0; i < names.size(); ++i) {
        const ChannelInfo& ch = info.chs[i];
        if (ch.ch_name != names[i].to_string() || ch.kind != o["kinds"][i].to_integer() || ch.chpos.coil_type != o["coil_types"][i].to_integer() || ch.unit != o["units"][i].to_integer()) {
            return std::format("channel {} differs", i);
        }
        if (reader.calibrations()[i] != o["cal"][i].to_double() || ch.cal != static_cast<float>(o["cal"][i].to_double())) {
            return std::format("the cal of {} differs: {}", ch.ch_name, reader.calibrations()[i]);
        }
    }
    if (o["meas_date_us"].to_integer() != meas_date_us(info) || info.utc_offset != o["utc_offset"].to_string() || info.description != o["description"].to_string()) {
        return std::format("meas_date, utc_offset or description differ: {} {} {}", meas_date_us(info), info.utc_offset, info.description);
    }
    const JSONObject& subject = o["subject_info"].to_object();
    if (reader.subject().id != subject["his_id"].to_string() || reader.subject().firstName != subject["first_name"].to_string() || reader.subject().lastName != subject["last_name"].to_string()) {
        return "the subject differs";
    }
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    if (!raw->read_raw_segment(data, times) || data.cols() != o["n_times"].to_integer()) {
        return "the data cannot be read";
    }
    for (std::size_t c = 0; c < names.size(); ++c) {
        const std::vector<double> native = reader.readNativeSamples(static_cast<int>(c), 0, static_cast<long>(data.cols()));
        if (nativeValues) {
            const JSONArray& expected = o["native"][c].to_array();
            for (std::size_t s = 0; s < expected.size(); ++s) {
                if (!same(native[s], expected[s])) {
                    return std::format("native sample {} of {} differs: {}", s, names[c].to_string(), native[s]);
                }
            }
        } else if (sha_of(native) != o["native_sha256"][c].to_string()) {
            return std::format("the native samples of {} differ", names[c].to_string());
        }
        // the values in V: the native samples times cal, MNE-Python's bit for bit where its cal is the same
        const double cal = o["cal"][c].to_double();
        std::vector<double> row(static_cast<std::size_t>(data.cols()));
        for (Eigen::Index s = 0; s < data.cols(); ++s) {
            row[static_cast<std::size_t>(s)] = data(static_cast<Eigen::Index>(c), s);
            if (!(row[static_cast<std::size_t>(s)] == native[static_cast<std::size_t>(s)] * cal || (std::isnan(row[static_cast<std::size_t>(s)]) && std::isnan(native[static_cast<std::size_t>(s)])))) {
                return std::format("sample {} of {} is not its native value times cal", s, names[c].to_string());
            }
        }
        if (cal == o["cal_mne_python"][c].to_double() && sha_of(row) != o["data_sha256_mne_python"][c].to_string()) {
            return std::format("the data of {} differ from MNE-Python's", names[c].to_string());
        }
    }
    return check_annotations(raw->annotations, o["annotations"].to_array());
}

/** Copies a session into a temporary directory. */
std::filesystem::path copy_session(const TemporaryDirectory& dir, const std::string& name)
{
    const auto target = dir.path() / name;
    std::filesystem::copy(kData / "plain.mefd", target, std::filesystem::copy_options::recursive);
    return target;
}

/** Overwrites bytes of a file. */
void poke(const std::filesystem::path& path, std::streamoff offset, const void* bytes, std::size_t size)
{
    std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
    f.seekp(offset);
    f.write(static_cast<const char*>(bytes), static_cast<std::streamsize>(size));
}

template<typename T>
T peek(const std::filesystem::path& path, std::streamoff offset)
{
    std::ifstream f(path, std::ios::binary);
    f.seekg(offset);
    T value{};
    f.read(reinterpret_cast<char*>(&value), sizeof(T));
    return value;
}

/** The CRC of MEF 3 (Koopman's polynomial, reflected), to rewrite a block after changing it. */
std::uint32_t mef_crc(const std::vector<char>& bytes, std::size_t from)
{
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::size_t i = from; i < bytes.size(); ++i) {
        crc ^= static_cast<std::uint8_t>(bytes[i]);
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1U) != 0 ? (crc >> 1U) ^ 0xEB31D82EU : crc >> 1U;
        }
    }
    return crc;
}

} // namespace

//=============================================================================================================

class TestIoMefPython
{
public:
    void aes128MatchesFips197()
    {
        // FIPS 197, appendix C.1: AES-128
        AES128::Block key{};
        std::array<std::byte, 16> block{};
        for (std::size_t i = 0; i < 16; ++i) {
            key[i] = static_cast<std::byte>(i);
            block[i] = static_cast<std::byte>(i * 0x11);
        }
        const AES128 aes(key);
        aes.encrypt(block);
        MNE_COMPARE(to_hex(block), std::string("69c4e0d86a7b0430d8cdb78070b4c55a"));
        aes.decrypt(block);
        MNE_COMPARE(to_hex(block), std::string("00112233445566778899aabbccddeeff"));
    }

    void readsGeneratedSessions()
    {
        MNE_VERIFY(oracle()["sessions"].to_object().size() == 2);
        for (const JSONValue& entry : oracle()["sessions"]["plain.mefd"].to_array()) {
            const std::string result = check_session(kData / "plain.mefd", entry.to_object(), true);
            MNE_VERIFY2(result.empty(), result.c_str());
        }
        const JSONArray& encrypted = oracle()["sessions"]["encrypted.mefd"].to_array();
        MNE_COMPARE(encrypted[0]["password"].to_string(), std::string("subj-L2"));
        const std::string level2 = check_session(kData / "encrypted.mefd", encrypted[0].to_object(), true);
        MNE_VERIFY2(level2.empty(), level2.c_str());

        // The level 1 password opens section 2, the data and the records, not section 3: the times stay offset by
        // the recording time offset (1000 s) and the subject is unknown; pymef fails here
        MNE_VERIFY(encrypted[1]["error"].to_string().find("sfreq") != std::string::npos);
        MEFReader level1;
        MNE_VERIFY(level1.load(kData / "encrypted.mefd", "chan-L1").has_value());
        MNE_COMPARE(level1.accessLevel(), 1);
        const Info info = level1.info();
        MNE_COMPARE(meas_date_us(info), encrypted[0]["meas_date_us"].to_integer() - 1000000000);
        MNE_VERIFY(info.utc_offset.empty() && level1.subject().id.empty() && info.description == "encrypted");
        for (int c = 0; c < 2; ++c) {
            const std::vector<double> native = level1.readNativeSamples(c, 0, 700);
            for (std::size_t s = 0; s < native.size(); ++s) {
                MNE_VERIFY(same(native[s], encrypted[0]["native"][static_cast<std::size_t>(c)][s]));
            }
        }
        const std::string annotations = check_annotations(level1.annotations(), encrypted[0]["annotations"].to_array());
        MNE_VERIFY2(annotations.empty(), annotations.c_str());

        // Without a password or with a wrong one the session is refused, as MNE-Python refuses it
        MNE_VERIFY(encrypted[2]["error"].to_string().find("password is invalid") != std::string::npos);
        MNE_COMPARE(read_raw_mef(kData / "encrypted.mefd").error().code, ErrorCode::InvalidArgument);
        MNE_COMPARE(read_raw_mef(kData / "encrypted.mefd", "wrong").error().code, ErrorCode::InvalidArgument);
        MNE_COMPARE(read_raw_mef(kData / "encrypted.mefd", "far-too-long-password").error().code, ErrorCode::InvalidArgument);
        // ... and the password of an unencrypted session is ignored
        MNE_VERIFY(read_raw_mef(kData / "plain.mefd", "x").has_value());
    }

    void differsFromMnePythonWhereItIsWrong()
    {
        const JSONObject& o = oracle()["sessions"]["plain.mefd"][0].to_object();
        // LA2: units conversion factor -0.25 of microvolts: inverted values, MNE-Python ignores the factor
        MNE_COMPARE(o["ch_names"][2].to_string(), std::string("LA2"));
        MNE_COMPARE(o["units_conversion_factor"][2].to_double(), -0.25);
        MNE_COMPARE(o["cal"][2].to_double(), -2.5e-7);
        MNE_COMPARE(o["cal_mne_python"][2].to_double(), 1e-6);
        // The EDF annotation of LA1 0.5 s after the start of the segment that follows a gap of 2 s: at
        // 1000 / 256 + 0.5 s, where MNE-Python puts it 2 s later, after the end of the data, and drops it
        const JSONArray& mine = o["annotations"].to_array();
        const JSONArray& mnePython = o["annotations_mne_python"].to_array();
        MNE_COMPARE(mine.size(), mnePython.size() + 1);
        const JSONValue& last = mine[mine.size() - 1];
        MNE_COMPARE(last["description"].to_string(), std::string("EDFA: after gap"));
        MNE_COMPARE(last["onset"].to_double(), 1000.0 / 256.0 + 0.5);
        for (std::size_t i = 0; i < mnePython.size(); ++i) {
            MNE_COMPARE(mine[i]["onset"].to_double(), mnePython[i]["onset"].to_double());
            MNE_COMPARE(mine[i]["description"].to_string(), mnePython[i]["description"].to_string());
        }
    }

    void readsMNETestingSession()
    {
        const std::filesystem::path session = testing_session();
        if (session.empty() || !oracle()["testing"].is_object()) {
            MNE_SKIP("MNE-Python's testing data (MEF) is not available");
        }
        const std::string result = check_session(session, oracle()["testing"].to_object(), false);
        MNE_VERIFY2(result.empty(), result.c_str());
    }

    void readsThroughReadRaw()
    {
        auto raw = read_raw(kData / "plain.mefd");
        MNE_VERIFY(raw.has_value());
        MNE_VERIFY(read_raw(path_from_utf8(utf8_from_path(kData / "plain.mefd") + "/")).has_value());
        MEFReader reader;
        MNE_VERIFY(reader.supports_extension(".MEFD") && !reader.supports_extension(".mef"));
        MNE_COMPARE(std::string(reader.format_name()), std::string("MEF3"));
        MNE_VERIFY(reader.open(kData / "plain.mefd") && reader.open(kData / "plain.mefd"));
        MNE_COMPARE(reader.channel_count(), 3);
        MNE_COMPARE(reader.sample_count(), 1600L);
        MNE_COMPARE(reader.sfreq(), 256.0F);
        // a segment across the discontinuity, in single precision too
        const Eigen::MatrixXf part = reader.read_raw_segment(990, 1010);
        const Eigen::MatrixXd full = reader.read_raw_segment_double(0, 1600);
        MNE_VERIFY(part.cols() == 20 && part(0, 15) == static_cast<float>(full(0, 1005)));
        MNE_VERIFY(reader.read_raw_segment_double(5, 5).size() == 0 && reader.read_raw_segment_double(0, 1601).size() == 0);
        MNE_VERIFY(reader.readNativeSamples(3, 0, 10).empty() && reader.readNativeSamples(0, -1, 10).empty());
        MNE_VERIFY(!reader.open(kData / "encrypted.mefd"));
        const MEFReader none;
        MNE_VERIFY(none.annotations().empty() && none.subject().id.empty() && none.calibrations().empty() && none.accessLevel() == 0);
        MNE_VERIFY(none.sample_count() == 0 && none.channel_count() == 0 && none.sfreq() == 0.0F && none.info().chs.empty());
    }

    void refusesDamagedSessions()
    {
        const TemporaryDirectory dir;
        MNE_COMPARE(read_raw_mef(kData / "mef_oracle.json").error().code, ErrorCode::Io);
        std::filesystem::create_directory(dir.path() / "empty.mefd");
        MNE_COMPARE(read_raw_mef(dir.path() / "empty.mefd").error().code, ErrorCode::InvalidArgument);

        const auto tmet = [](const std::filesystem::path& s) {
            return s / "LA1.timd" / "LA1-000000.segd" / "LA1-000000.tmet";
        };
        const auto refused = [&](const std::string& name, const std::function<void(const std::filesystem::path&)>& damage, ErrorCode code) {
            const auto s = copy_session(dir, name);
            damage(s);
            const auto read = read_raw_mef(s);
            return !read && read.error().code == code;
        };
        const double sfreq = 512.0;
        const std::int64_t samples = 999;
        const std::uint8_t two = 2;
        const std::uint8_t bigEndian = 0;
        const std::int64_t tooMany = 1000;
        const std::uint32_t noBlocks = 0;
        MNE_VERIFY(refused("short.mefd", [&](const auto& s) { std::filesystem::resize_file(tmet(s), 2000); }, ErrorCode::Format));
        MNE_VERIFY(refused("headerless.mefd", [&](const auto& s) { std::filesystem::resize_file(tmet(s), 100); }, ErrorCode::Format));
        MNE_VERIFY(refused("type.mefd", [&](const auto& s) { poke(tmet(s), 8, "tdat", 4); }, ErrorCode::Format));
        MNE_VERIFY(refused("version.mefd", [&](const auto& s) { poke(tmet(s), 13, &two, 1); }, ErrorCode::Unsupported));
        MNE_VERIFY(refused("endian.mefd", [&](const auto& s) { poke(tmet(s), 15, &bigEndian, 1); }, ErrorCode::Unsupported));
        MNE_VERIFY(refused("sfreq.mefd", [&](const auto& s) { poke(tmet(s), 8720, &sfreq, 8); }, ErrorCode::InvalidArgument));
        MNE_VERIFY(refused("samples.mefd", [&](const auto& s) { poke(tmet(s), 8920, &samples, 8); }, ErrorCode::InvalidArgument));
        const std::int64_t unheld = std::int64_t{1} << 39;
        MNE_VERIFY(refused("unheld.mefd", [&](const auto& s) { poke(tmet(s), 8920, &unheld, 8); }, ErrorCode::Format));
        MNE_VERIFY(refused("blocks.mefd", [&](const auto& s) { poke(tmet(s), 8944, &noBlocks, 4); }, ErrorCode::Format));
        MNE_VERIFY(refused("indices.mefd", [&](const auto& s) { poke(s / "LA1.timd" / "LA1-000000.segd" / "LA1-000000.tidx", 32, &tooMany, 8); }, ErrorCode::Format));
        MNE_VERIFY(refused("nosegments.mefd", [&](const auto& s) { std::filesystem::remove_all(s / "ECG.timd" / "ECG-000000.segd"); std::filesystem::remove_all(s / "ECG.timd" / "ECG-000001.segd"); }, ErrorCode::Format));
        MNE_VERIFY(refused("noindex.mefd", [&](const auto& s) { std::filesystem::remove(s / "LA1.timd" / "LA1-000000.segd" / "LA1-000000.tidx"); }, ErrorCode::Io));

        // A block whose CRC fails is read as NaN, the others as before; damaged records are skipped
        std::filesystem::create_directory(dir.path() / "crc");
        const auto s = copy_session(dir, "crc/plain.mefd");
        const auto tdat = s / "LA2.timd" / "LA2-000000.segd" / "LA2-000000.tdat";
        const std::uint8_t garbage = 0x55;
        poke(tdat, 1024 + 310, &garbage, 1);
        std::filesystem::resize_file(s / "plain.rdat", 1100);
        MEFReader reader;
        MNE_VERIFY(reader.load(s, "").has_value());
        const std::vector<double> damaged = reader.readNativeSamples(2, 0, 256);
        MNE_VERIFY(MEFReader().readNativeSamples(2, 0, 256).empty());
        MNE_VERIFY(std::isnan(damaged[0]) && std::isnan(damaged[127]) && !std::isnan(damaged[128]));
        // the session's records file cut in its second record: the first of its eight records is left
        MEFReader whole;
        MNE_VERIFY(whole.load(kData / "plain.mefd", "").has_value());
        MNE_COMPARE(reader.annotations().size() + 7, whole.annotations().size());
    }

    void readsUnitsPasswordsAndRecordsAsMnePython()
    {
        // Units as MNE-Python's _get_mef_units_scale, times the units conversion factor of ECG (0.001, in mV): the
        // micro sign is u; a description it does not know (here after decoding the UTF-8 with errors="ignore":
        // invalid bytes dropped) scales by 1. cal is computed: within 1e-6 relative (single precision)
        const TemporaryDirectory dir;
        const auto with_units = [&](const std::string& name, std::string_view units) {
            const auto s = copy_session(dir, name);
            for (const char* segment : {"ECG-000000", "ECG-000001"}) {
                const std::string field = std::string(units) + std::string(1, '\0');
                poke(s / "ECG.timd" / (std::string(segment) + ".segd") / (std::string(segment) + ".tmet"), 8768, field.data(), field.size());
            }
            return read_raw_mef(s);
        };
        const auto micro = with_units("micro.mefd", "\xC2\xB5V");
        MNE_VERIFY(micro.has_value() && std::abs(micro->info.chs[0].cal / 1e-9F - 1.0F) < 1e-6F);
        const auto unknown = with_units("unknown.mefd", "\xFF\xE2\x82\xACm\xF0\x9F\x98\x80V");
        MNE_VERIFY(unknown.has_value() && std::abs(unknown->info.chs[0].cal / 1e-3F - 1.0F) < 1e-6F);

        // Passwords are taken character by character (the low byte of each): none of these opens the session
        for (const char* password : {"p\xC3\xA4ss", "\xE2\x82\xACuro", "\xF0\x9D\x84\x9E-clef"}) {
            MNE_COMPARE(read_raw_mef(kData / "encrypted.mefd", password).error().code, ErrorCode::InvalidArgument);
        }

        // Records: one of a type MEF 3 does not define, one encrypted without the password, and a header that
        // promises more records than the file holds are each left out, the others read as before
        MEFReader original;
        MNE_VERIFY(original.load(kData / "plain.mefd", "").has_value());
        const Annotations& all = original.annotations();
        const auto records = [&](const std::string& name, std::streamoff offset, const std::string& bytes) {
            // the session keeps its name, which its records file carries
            std::filesystem::create_directory(dir.path() / name);
            const auto s = copy_session(dir, name + "/plain.mefd");
            poke(s / "plain.rdat", offset, bytes.data(), bytes.size());
            MEFReader reader;
            if (!reader.load(s, "")) {
                return -2L;
            }
            const Annotations kept = reader.annotations();
            const bool subset = std::ranges::all_of(kept, [&all](const Annotation& a) { return std::ranges::find(all, a) != all.end(); });
            return subset ? static_cast<long>(all.size()) - static_cast<long>(kept.size()) : -1L;
        };
        MNE_COMPARE(records("unknown-record", 1024 + 4, "Xyzw"), 1L);
        MNE_COMPARE(records("encrypted-record", 1024 + 11, std::string(1, '\1')), 1L);
        const std::int64_t more = 1000;
        MNE_COMPARE(records("more-records", 32, std::string(reinterpret_cast<const char*>(&more), 8)), 0L);
    }

    void decodesScaledAndDetrendedBlocks()
    {
        // The RED header asks to unscale (scale factor > 1) and to retrend (slope, intercept): x * 2, then x + c
        // for the c-th sample (closed form); the block is rewritten with its CRC
        const TemporaryDirectory dir;
        const auto s = copy_session(dir, "lossy.mefd");
        const auto tdat = s / "ECG.timd" / "ECG-000000.segd" / "ECG-000000.tdat";
        MEFReader original;
        MNE_VERIFY(original.load(kData / "plain.mefd", "").has_value());
        const std::vector<double> before = original.readNativeSamples(0, 0, 128);
        std::ifstream in(tdat, std::ios::binary);
        in.seekg(1024);
        std::vector<char> block(peek<std::uint32_t>(tdat, 1024 + 36));
        in.read(block.data(), static_cast<std::streamsize>(block.size()));
        in.close();
        const float scale = 2.0F;
        const float slope = 1.0F;
        const float intercept = 0.0F;
        std::memcpy(block.data() + 24, &scale, 4);
        std::memcpy(block.data() + 16, &slope, 4);
        std::memcpy(block.data() + 20, &intercept, 4);
        const std::uint32_t crc = mef_crc(block, 4);
        std::memcpy(block.data(), &crc, 4);
        poke(tdat, 1024, block.data(), block.size());
        MEFReader lossy;
        MNE_VERIFY(lossy.load(s, "").has_value());
        const std::vector<double> after = lossy.readNativeSamples(0, 0, 128);
        for (std::size_t i = 0; i < 128; ++i) {
            MNE_COMPARE(after[i], before[i] * 2.0 + static_cast<double>(i + 1));
        }
    }
};

//=============================================================================================================

MNE_TEST_MAIN(TestIoMefPython, MNE_TEST(aes128MatchesFips197), MNE_TEST(readsGeneratedSessions), MNE_TEST(differsFromMnePythonWhereItIsWrong), MNE_TEST(readsMNETestingSession), MNE_TEST(readsThroughReadRaw), MNE_TEST(refusesDamagedSessions), MNE_TEST(readsUnitsPasswordsAndRecordsAsMnePython), MNE_TEST(decodesScaledAndDetrendedBlocks))
