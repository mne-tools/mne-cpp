//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_string_utils.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests the string and path helpers against the QString and QFileInfo calls they replace: the expected
 *           values are those Qt 6.12 gave when the test left Qt Test (TASK 26), or a closed form.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

#ifdef _WIN32
constexpr const char* kSelf = "test_base_string_utils.exe";
#else
constexpr const char* kSelf = "test_base_string_utils";
#endif

/** RFC 4648 base64 of @p data, standard or URL-safe without padding: the closed form QByteArray::toBase64 follows. */
std::string reference_base64(const std::vector<std::byte>& data, bool url)
{
    const char* alphabet = url ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                               : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const std::size_t n = std::min<std::size_t>(3, data.size() - i);
        std::uint32_t block = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            block = (block << 8) | (k < n ? std::to_integer<std::uint32_t>(data[i + k]) : 0u);
        }
        for (std::size_t k = 0; k < 4; ++k) {
            if (k <= n) {
                out += alphabet[(block >> (18 - 6 * k)) & 63u];
            } else if (!url) {
                out += '=';
            }
        }
    }
    return out;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestUtilsStringUtils
 *
 * @brief Tests the helpers in utils/string_utils.h.
 */
class TestUtilsStringUtils
{
public:
    void trimmedMatchesQString_data();
    void trimmedMatchesQString();
    void splitMatchesQString_data();
    void splitMatchesQString();
    void splitWhitespaceMatchesQString();
    void caseHelpersMatchQString();
    void nameListHelpersMatchQStringList();
    void toDoubleMatchesQString_data();
    void toDoubleMatchesQString();
    void toIntMatchesQString_data();
    void toIntMatchesQString();
    void toDoubleIgnoresTheLocale();
    void utf8PathsRoundTrip();
    void latin1AndUtf8MatchQString();
    void toHexMatchesQByteArray();
    void base64MatchesQByteArray();
    void iso8601MatchesQDateTime_data();
    void iso8601MatchesQDateTime();
    void iso8601RejectsMalformedText();
    void formatNumberMatchesQString_data();
    void formatNumberMatchesQString();
    void tieAwayFromZeroMatchesQString_data();
    void tieAwayFromZeroMatchesQString();
    void executableDirIsTheApplicationDir();
    void resourcePathPrefersTheInstalledResources();
};

//=============================================================================================================

void TestUtilsStringUtils::trimmedMatchesQString_data()
{
    mne::test::add_column<std::string>("text");
    mne::test::add_column<std::string>("expected");
    mne::test::new_row("empty") << "" << "";
    mne::test::new_row("blank") << " \t\r\n\v\f " << "";
    mne::test::new_row("both sides") << "\t MEG 0113 \r\n"
                                     << "MEG 0113";
    mne::test::new_row("inner kept") << "a  b" << "a  b";
    mne::test::new_row("none") << "EEG001" << "EEG001";
}

//=============================================================================================================

void TestUtilsStringUtils::trimmedMatchesQString()
{
    MNE_FETCH(std::string, text);
    MNE_FETCH(std::string, expected);
    MNE_COMPARE(std::string(trimmed(text)), expected);
}

//=============================================================================================================

void TestUtilsStringUtils::splitMatchesQString_data()
{
    mne::test::add_column<std::string>("text");
    mne::test::add_column<bool>("skipEmpty");
    mne::test::add_column<StringList>("expected");
    for (const bool skip : {false, true}) {
        const char* suffix = skip ? " skip empty" : "";
        mne::test::add_row("empty%s", suffix) << "" << skip << (skip ? StringList{} : StringList{""});
        mne::test::add_row("one field%s", suffix) << "Fp1" << skip << StringList{"Fp1"};
        mne::test::add_row("fields%s", suffix) << "Fp1,Fp2,Cz" << skip << StringList{"Fp1", "Fp2", "Cz"};
        mne::test::add_row("empty fields%s", suffix) << ",Fp1,,Cz," << skip << (skip ? StringList{"Fp1", "Cz"} : StringList{"", "Fp1", "", "Cz", ""});
        mne::test::add_row("only separators%s", suffix) << ",," << skip << (skip ? StringList{} : StringList{"", "", ""});
    }
}

//=============================================================================================================

void TestUtilsStringUtils::splitMatchesQString()
{
    MNE_FETCH(std::string, text);
    MNE_FETCH(bool, skipEmpty);
    MNE_FETCH(StringList, expected);
    const StringList actual = split(text, ',', skipEmpty);
    MNE_COMPARE(actual.size(), expected.size());
    for (std::size_t i = 0; i < actual.size(); ++i) {
        MNE_COMPARE(actual[i], expected[i]);
    }
}

//=============================================================================================================

void TestUtilsStringUtils::splitWhitespaceMatchesQString()
{
    const std::vector<std::pair<const char*, StringList>> cases = {{"", {}},
                                                                   {"   ", {}},
                                                                   {"MEG0113", {"MEG0113"}},
                                                                   {"  9.000  0.07303\t-0.01983 \r\n", {"9.000", "0.07303", "-0.01983"}},
                                                                   {"a\v\fb\n\nc", {"a", "b", "c"}}};
    for (const auto& [text, expected] : cases) {
        const std::vector<std::string_view> actual = split_whitespace(text);
        MNE_COMPARE(actual.size(), expected.size());
        for (std::size_t i = 0; i < actual.size(); ++i) {
            MNE_COMPARE(std::string(actual[i]), expected[i]);
        }
    }
}

//=============================================================================================================

void TestUtilsStringUtils::nameListHelpersMatchQStringList()
{
    const StringList names{"MEG 0113", "EEG 001", "STI 014", "EEG 001"};
    // QStringList::indexOf: the first match, case-sensitive, -1 for none
    const std::vector<std::pair<const char*, int>> cases = {{"MEG 0113", 0}, {"EEG 001", 1}, {"STI 014", 2}, {"eeg 001", -1}, {"", -1}};
    for (const auto& [name, expected] : cases) {
        MNE_COMPARE(index_of(names, name), expected);
        MNE_COMPARE(std::ranges::contains(names, name), expected >= 0);
    }
    MNE_COMPARE(join(names, ", "), std::string("MEG 0113, EEG 001, STI 014, EEG 001"));
    MNE_COMPARE(join({}, ","), std::string());
    MNE_COMPARE(join({"Cz"}, ","), std::string("Cz"));
}

//=============================================================================================================

void TestUtilsStringUtils::caseHelpersMatchQString()
{
    MNE_COMPARE(to_lower("Brain-Vision_V1.0 eeg"), std::string("brain-vision_v1.0 eeg"));
    MNE_VERIFY(iequals("NIFTI", "nifti"));
    MNE_VERIFY(iequals("", ""));
    MNE_VERIFY(!iequals("nii", "nii.gz"));
    MNE_VERIFY(!iequals("abc", "abd"));
    MNE_COMPARE(iequals("Fp1", "fP1"), true);
    // Bytes outside ASCII are compared as they are, so UTF-8 text never changes length.
    MNE_COMPARE(to_lower("\xc3\x84"), std::string("\xc3\x84"));
}

//=============================================================================================================

void TestUtilsStringUtils::toDoubleMatchesQString_data()
{
    mne::test::add_column<std::string>("text");
    mne::test::add_column<bool>("ok");
    mne::test::add_column<double>("expected");
    constexpr double inf = std::numeric_limits<double>::infinity();
    const std::vector<std::tuple<const char*, bool, double>> rows = {{"0", true, 0.0},
                                                                     {"-1.5", true, -1.5},
                                                                     {"1e-3", true, 0.001},
                                                                     {"  2.25 ", true, 2.25},
                                                                     {"+7", true, 7.0},
                                                                     {".5", true, 0.5},
                                                                     {"1.", true, 1.0},
                                                                     {"3.4e38", true, 3.4e38},
                                                                     {"1e400", false, inf},
                                                                     {"nan", true, std::numeric_limits<double>::quiet_NaN()},
                                                                     {"inf", true, inf},
                                                                     {"-inf", true, -inf},
                                                                     {"", false, 0.0},
                                                                     {" ", false, 0.0},
                                                                     {"abc", false, 0.0},
                                                                     {"1.5x", false, 0.0},
                                                                     {"1,5", false, 0.0},
                                                                     {"--1", false, 0.0},
                                                                     {"0x10", false, 0.0},
                                                                     {"1e-320", true, 1e-320},
                                                                     {"4.9e-324", true, 4.9e-324},
                                                                     {"1e-400", false, 0.0},
                                                                     {"1.7976931348623157e308", true, 1.7976931348623157e308},
                                                                     {"2.2250738585072014e-308", true, 2.2250738585072014e-308},
                                                                     {"-0", true, -0.0},
                                                                     {"1e", false, 0.0},
                                                                     {"e5", false, 0.0},
                                                                     {"+-1", false, 0.0}};
    for (const auto& [text, ok, expected] : rows) {
        mne::test::new_row(text[0] ? text : "(empty)") << std::string(text) << ok << expected;
    }
}

//=============================================================================================================

void TestUtilsStringUtils::toDoubleMatchesQString()
{
    MNE_FETCH(std::string, text);
    MNE_FETCH(bool, ok);
    MNE_FETCH(double, expected);
    const std::optional<double> actual = to_double(text);
    MNE_COMPARE(actual.has_value(), ok);
    if (ok) {
        if (std::isnan(expected)) {
            MNE_VERIFY(std::isnan(*actual));
        } else {
            MNE_COMPARE(*actual, expected);
        }
    }
}

//=============================================================================================================

void TestUtilsStringUtils::toIntMatchesQString_data()
{
    mne::test::add_column<std::string>("text");
    mne::test::add_column<bool>("ok");
    mne::test::add_column<int>("expected");
    const std::vector<std::tuple<const char*, bool, int>> rows = {{"0", true, 0},
                                                                  {"-42", true, -42},
                                                                  {" 17 ", true, 17},
                                                                  {"+5", true, 5},
                                                                  {"2147483647", true, 2147483647},
                                                                  {"-2147483648", true, std::numeric_limits<int>::min()},
                                                                  {"2147483648", false, 0},
                                                                  {"", false, 0},
                                                                  {"1.0", false, 0},
                                                                  {"12a", false, 0},
                                                                  {"0x1F", false, 0}};
    for (const auto& [text, ok, expected] : rows) {
        mne::test::new_row(text[0] ? text : "(empty)") << std::string(text) << ok << expected;
    }
}

//=============================================================================================================

void TestUtilsStringUtils::toIntMatchesQString()
{
    MNE_FETCH(std::string, text);
    MNE_FETCH(bool, ok);
    MNE_FETCH(int, expected);
    const std::optional<int> actual = to_int(text);
    MNE_COMPARE(actual.has_value(), ok);
    if (ok) {
        MNE_COMPARE(*actual, expected);
    }
}

//=============================================================================================================

void TestUtilsStringUtils::toDoubleIgnoresTheLocale()
{
    // QCoreApplication adopts the environment's locale, where the decimal separator may be a comma.
    const std::string previous = std::setlocale(LC_ALL, nullptr);
    bool german = false;
    for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "German_Germany.1252"}) {
        german = german || std::setlocale(LC_ALL, name) != nullptr;
    }
    const std::optional<double> point = to_double("1.5");
    const std::optional<double> comma = to_double("1,5");
    std::setlocale(LC_ALL, previous.c_str());
    if (!german) {
        MNE_SKIP("No German locale installed");
    }
    MNE_COMPARE(point, std::optional<double>(1.5));
    MNE_VERIFY(!comma);
}

//=============================================================================================================

void TestUtilsStringUtils::utf8PathsRoundTrip()
{
    // On Windows std::filesystem::path(std::string) assumes the ANSI code page, not UTF-8.
    const TemporaryDirectory dir("test_base_string_utils");
    MNE_VERIFY(dir.is_valid());
    const std::u8string name = u8"sub-\u00e4\u00f6_\u65e5\u672c.fif";
    const std::string nameUtf8(name.begin(), name.end());
    const std::string utf8 = utf8_from_path(dir.path()) + "/" + nameUtf8;

    const std::filesystem::path path = path_from_utf8(utf8);
    MNE_COMPARE(utf8_from_path(path), utf8);
    {
        std::ofstream out(path, std::ios::binary);
        out << "x";
    }
    // The file has the name in the directory, read back without path_from_utf8
    MNE_VERIFY(std::filesystem::exists(dir.path() / std::filesystem::path(name)));
    MNE_COMPARE(utf8_from_path(path.filename()), nameUtf8);
    MNE_COMPARE(utf8_from_path(path.extension()), std::string(".fif"));

    // A name that is not UTF-8 (from a damaged or legacy file) is a path too: Latin-1 on Windows, the bytes elsewhere
    const std::filesystem::path legacy = path_from_utf8("caf\xe9.fdt");
#ifdef _WIN32
    MNE_COMPARE(utf8_from_path(legacy), std::string("caf\xc3\xa9.fdt"));
#else
    MNE_COMPARE(utf8_from_path(legacy), std::string("caf\xe9.fdt"));
#endif
}

//=============================================================================================================

void TestUtilsStringUtils::latin1AndUtf8MatchQString()
{
    std::string every;
    for (int byte = 0; byte < 256; ++byte) {
        every.push_back(static_cast<char>(byte));
    }
    // Latin-1 is the first 256 code points: one UTF-8 byte below 0x80, two from there
    std::string utf8;
    for (int byte = 0; byte < 256; ++byte) {
        if (byte < 0x80) {
            utf8.push_back(static_cast<char>(byte));
        } else {
            utf8.push_back(static_cast<char>(0xC0 | (byte >> 6)));
            utf8.push_back(static_cast<char>(0x80 | (byte & 0x3F)));
        }
    }
    MNE_COMPARE(latin1_to_utf8(every), utf8);
    MNE_COMPARE(latin1_to_utf8("\xB5V"), std::string("\xC2\xB5V"));

    MNE_VERIFY(is_utf8(""));
    MNE_VERIFY(is_utf8("plain ASCII"));
    MNE_VERIFY(is_utf8("\xC2\xB5V \xE6\x97\xA5 \xF0\x9F\x98\x80"));
    MNE_VERIFY(!is_utf8("\xB5V"));            // Latin-1 micro sign
    MNE_VERIFY(!is_utf8("\xC2"));             // cut short
    MNE_VERIFY(!is_utf8("\xC0\xAF"));         // overlong
    MNE_VERIFY(!is_utf8("\xED\xA0\x80"));     // surrogate
    MNE_VERIFY(!is_utf8("\xF4\x90\x80\x80")); // above U+10FFFF
}

//=============================================================================================================

void TestUtilsStringUtils::toHexMatchesQByteArray()
{
    std::vector<std::byte> every;
    every.reserve(256);
    for (int byte = 0; byte < 256; ++byte) {
        every.push_back(static_cast<std::byte>(byte));
    }
    std::string hex;
    for (int byte = 0; byte < 256; ++byte) {
        hex += "0123456789abcdef"[byte >> 4];
        hex += "0123456789abcdef"[byte & 15];
    }
    MNE_COMPARE(to_hex(every), hex);
    MNE_COMPARE(to_hex({}), std::string());
}

//=============================================================================================================

void TestUtilsStringUtils::base64MatchesQByteArray()
{
    std::vector<std::byte> data;
    data.reserve(300);
    for (std::size_t n = 0; n <= 300; ++n) {
        const std::string standard = to_base64(data);
        const std::string url = to_base64(data, true);
        MNE_COMPARE(standard, reference_base64(data, false));
        MNE_COMPARE(url, reference_base64(data, true));
        MNE_COMPARE(from_base64(standard), std::optional(data));
        MNE_COMPARE(from_base64(url), std::optional(data));
        data.push_back(static_cast<std::byte>((n * 151) + (n >> 2)));
    }
    MNE_COMPARE(from_base64("QU JD\nRA=="), std::optional(std::vector<std::byte>{std::byte{'A'}, std::byte{'B'}, std::byte{'C'}, std::byte{'D'}}));
    MNE_VERIFY(!from_base64("QUJD*"));
    MNE_VERIFY(!from_base64("QUJDR"));
    MNE_VERIFY(!from_base64("QQ==QQ=="));
}

//=============================================================================================================

void TestUtilsStringUtils::iso8601MatchesQDateTime_data()
{
    // The milliseconds since the epoch and the text of QDateTime (text without an offset taken as UTC)
    mne::test::add_column<std::string>("text");
    mne::test::add_column<std::int64_t>("milliseconds");
    mne::test::add_column<std::string>("seconds");
    mne::test::add_column<std::string>("withMilliseconds");
    mne::test::new_row("utc") << "2026-11-15T09:30:05Z" << std::int64_t(1794735005000) << "2026-11-15T09:30:05Z" << "2026-11-15T09:30:05.000Z";
    mne::test::new_row("milliseconds") << "2026-11-15T09:30:05.250Z" << std::int64_t(1794735005250) << "2026-11-15T09:30:05Z" << "2026-11-15T09:30:05.250Z";
    mne::test::new_row("microseconds") << "2026-11-15T09:30:05.250999Z" << std::int64_t(1794735005251) << "2026-11-15T09:30:05Z"
                                       << "2026-11-15T09:30:05.251Z";
    mne::test::new_row("offset") << "2026-11-15T09:30:05+02:00" << std::int64_t(1794727805000) << "2026-11-15T07:30:05Z" << "2026-11-15T07:30:05.000Z";
    mne::test::new_row("negative offset") << "1999-12-31T23:59:59.5-05:30" << std::int64_t(946704599500) << "2000-01-01T05:29:59Z"
                                          << "2000-01-01T05:29:59.500Z";
    mne::test::new_row("compact offset") << "2026-03-01T00:00:00+0100" << std::int64_t(1772319600000) << "2026-02-28T23:00:00Z"
                                         << "2026-02-28T23:00:00.000Z";
    mne::test::new_row("no seconds") << "2026-11-15T09:30Z" << std::int64_t(1794735000000) << "2026-11-15T09:30:00Z" << "2026-11-15T09:30:00.000Z";
    mne::test::new_row("leap day") << "2024-02-29T12:00:00Z" << std::int64_t(1709208000000) << "2024-02-29T12:00:00Z" << "2024-02-29T12:00:00.000Z";
    mne::test::new_row("epoch") << "1970-01-01T00:00:00Z" << std::int64_t(0) << "1970-01-01T00:00:00Z" << "1970-01-01T00:00:00.000Z";
    mne::test::new_row("date only") << "2026-11-15" << std::int64_t(1794700800000) << "2026-11-15T00:00:00Z" << "2026-11-15T00:00:00.000Z";
}

//=============================================================================================================

void TestUtilsStringUtils::iso8601MatchesQDateTime()
{
    MNE_FETCH(std::string, text);
    MNE_FETCH(std::int64_t, milliseconds);
    MNE_FETCH(std::string, seconds);
    MNE_FETCH(std::string, withMilliseconds);
    const std::optional<UtcTime> ours = parse_iso8601(text);
    MNE_VERIFY(ours);
    MNE_COMPARE(static_cast<std::int64_t>(ours->time_since_epoch().count()), milliseconds);
    MNE_COMPARE(format_iso8601(*ours), seconds);
    MNE_COMPARE(format_iso8601(*ours, true), withMilliseconds);
    MNE_COMPARE(parse_iso8601(format_iso8601(*ours, true)), ours);
}

//=============================================================================================================

void TestUtilsStringUtils::iso8601RejectsMalformedText()
{
    for (const std::string_view text : {"", "2026-11", "2026-13-01T00:00:00Z", "2026-02-30T00:00:00Z", "2026-11-15T24:00:00Z",
                                        "2026-11-15T09:60:00Z", "2026-11-15T09:30:00X", "2026-11-15T09:30:00Z trailing", "26-11-15T09:30Z",
                                        "2026-11-15T09:30:00+25:00", "2026-11-15T09:30:00."}) {
        MNE_VERIFY2(!parse_iso8601(text), std::string(text).c_str());
    }
    MNE_COMPARE(parse_iso8601("2026-11-15 09:30:00"), parse_iso8601("2026-11-15T09:30:00Z"));
}

//=============================================================================================================

void TestUtilsStringUtils::formatNumberMatchesQString_data()
{
    mne::test::add_column<double>("value");
    mne::test::add_column<char>("format");
    mne::test::add_column<int>("precision");
    mne::test::add_column<std::string>("expected");
    const double values[] = {0.0, 0.125, -0.125, 2.5, -2.5, 0.05, 1234.5678, 9.9996, -9.9996, 1e-7, 6.02214076e23, 0.00012345};
    const struct
    {
        char format;
        int precision;
    } formats[] = {{'f', 0}, {'f', 1}, {'f', 2}, {'f', 4}, {'e', 0}, {'e', 2}, {'e', 6}, {'g', 1}, {'g', 3}, {'g', 6}};
    // QString::number(value, format, precision), one line per value in the order of formats
    const std::array<std::array<const char*, 10>, 12> expected = {{
        {"0", "0.0", "0.00", "0.0000", "0e+00", "0.00e+00", "0.000000e+00", "0", "0", "0"},
        {"0", "0.1", "0.13", "0.1250", "1e-01", "1.25e-01", "1.250000e-01", "0.1", "0.125", "0.125"},
        {"-0", "-0.1", "-0.13", "-0.1250", "-1e-01", "-1.25e-01", "-1.250000e-01", "-0.1", "-0.125", "-0.125"},
        {"3", "2.5", "2.50", "2.5000", "3e+00", "2.50e+00", "2.500000e+00", "3", "2.5", "2.5"},
        {"-3", "-2.5", "-2.50", "-2.5000", "-3e+00", "-2.50e+00", "-2.500000e+00", "-3", "-2.5", "-2.5"},
        {"0", "0.1", "0.05", "0.0500", "5e-02", "5.00e-02", "5.000000e-02", "0.05", "0.05", "0.05"},
        {"1235", "1234.6", "1234.57", "1234.5678", "1e+03", "1.23e+03", "1.234568e+03", "1e+03", "1.23e+03", "1234.57"},
        {"10", "10.0", "10.00", "9.9996", "1e+01", "1.00e+01", "9.999600e+00", "1e+01", "10", "9.9996"},
        {"-10", "-10.0", "-10.00", "-9.9996", "-1e+01", "-1.00e+01", "-9.999600e+00", "-1e+01", "-10", "-9.9996"},
        {"0", "0.0", "0.00", "0.0000", "1e-07", "1.00e-07", "1.000000e-07", "1e-07", "1e-07", "1e-07"},
        {"602214075999999987023872", "602214075999999987023872.0", "602214075999999987023872.00", "602214075999999987023872.0000", "6e+23",
         "6.02e+23", "6.022141e+23", "6e+23", "6.02e+23", "6.02214e+23"},
        {"0", "0.0", "0.00", "0.0001", "1e-04", "1.23e-04", "1.234500e-04", "0.0001", "0.000123", "0.00012345"},
    }};
    for (std::size_t v = 0; v < std::size(values); ++v) {
        for (std::size_t f = 0; f < std::size(formats); ++f) {
            mne::test::add_row("%g %c%d", values[v], formats[f].format, formats[f].precision)
                << values[v] << formats[f].format << formats[f].precision << std::string(expected[v][f]);
        }
    }
}

//=============================================================================================================

void TestUtilsStringUtils::formatNumberMatchesQString()
{
    MNE_FETCH(double, value);
    MNE_FETCH(char, format);
    MNE_FETCH(int, precision);
    MNE_FETCH(std::string, expected);
    MNE_COMPARE(mne::format_number(value, format, precision), expected);
}

//=============================================================================================================

void TestUtilsStringUtils::tieAwayFromZeroMatchesQString_data()
{
    // The expected text is QString::number(value, 'f', decimals)
    mne::test::add_column<double>("value");
    mne::test::add_column<int>("decimals");
    mne::test::add_column<std::string>("expected");
    mne::test::new_row("0.125 at 2") << 0.125 << 2 << "0.13";
    mne::test::new_row("-0.125 at 2") << -0.125 << 2 << "-0.13";
    mne::test::new_row("2.5 at 0") << 2.5 << 0 << "3";
    mne::test::new_row("-3.5 at 0") << -3.5 << 0 << "-4";
    mne::test::new_row("0.1 at 1, no tie") << 0.1 << 1 << "0.1";
    mne::test::new_row("1.0625 at 3") << 1.0625 << 3 << "1.063";
}

//=============================================================================================================

void TestUtilsStringUtils::tieAwayFromZeroMatchesQString()
{
    MNE_FETCH(double, value);
    MNE_FETCH(int, decimals);
    MNE_FETCH(std::string, expected);
    MNE_COMPARE(std::format("{:.{}f}", mne::tie_away_from_zero(value, decimals), decimals), expected);
}

//=============================================================================================================

void TestUtilsStringUtils::executableDirIsTheApplicationDir()
{
    // The directory holds this executable and has its symbolic links resolved
    const std::filesystem::path directory = executable_dir();
    MNE_VERIFY(std::filesystem::is_regular_file(directory / kSelf));
    MNE_COMPARE(directory, std::filesystem::canonical(directory));
}

//=============================================================================================================

void TestUtilsStringUtils::resourcePathPrefersTheInstalledResources()
{
    const std::filesystem::path installed = executable_dir().parent_path() / "resources" / "general" / "coilDefinitions" / "coil_def.dat";
    if (!std::filesystem::exists(installed)) {
        MNE_SKIP("No resources next to the test binary");
    }
    MNE_COMPARE(resource_path("general/coilDefinitions/coil_def.dat"), installed);
    // Without installed resources the path is relative to the working directory, as before.
    MNE_COMPARE(resource_path("general/no_such_file.dat"), std::filesystem::path("../resources/general/no_such_file.dat"));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestUtilsStringUtils, MNE_TEST_DATA(trimmedMatchesQString), MNE_TEST_DATA(splitMatchesQString), MNE_TEST(splitWhitespaceMatchesQString), MNE_TEST(caseHelpersMatchQString), MNE_TEST(nameListHelpersMatchQStringList), MNE_TEST_DATA(toDoubleMatchesQString), MNE_TEST_DATA(toIntMatchesQString), MNE_TEST(toDoubleIgnoresTheLocale), MNE_TEST(utf8PathsRoundTrip), MNE_TEST(latin1AndUtf8MatchQString), MNE_TEST(toHexMatchesQByteArray), MNE_TEST(base64MatchesQByteArray), MNE_TEST_DATA(iso8601MatchesQDateTime), MNE_TEST(iso8601RejectsMalformedText), MNE_TEST_DATA(formatNumberMatchesQString), MNE_TEST_DATA(tieAwayFromZeroMatchesQString), MNE_TEST(executableDirIsTheApplicationDir), MNE_TEST(resourcePathPrefersTheInstalledResources))
