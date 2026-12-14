//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_bids_participants.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_participants() against mne_bids.read_participants.
 *
 * The expected participants were generated with MNE-BIDS 0.21.0 and MNE-Python 1.13.2
 * (data/make_participants_oracle.py, participants_oracle.json): mne_bids.read_participants of a participants.tsv with a
 * byte order mark, n/a, an age of 89+, numbers with spaces and exponents, infinite and NaN weights, acquisition times
 * in UTC and with offsets, a duplicated participant_id and a subject with and without sub-. Every value is compared
 * (none, number, UTC time or text). Closed form: an acquisition time without time zone is local time.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/base/temporary_directory.h>
#include <mne/io/bids/bids_participants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

std::filesystem::path data_file(const char* name)
{
    return std::filesystem::path(PARTICIPANTS_DATA_DIR) / name;
}

JSONDocument read_oracle()
{
    std::ifstream in(data_file("participants_oracle.json"));
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

/** A value as the oracle writes it: null, a number, {"utc": "YYYY-MM-DDTHH:MM:SS.ffffff"} or text. */
bool same(const BIDSParticipantValue& value, const JSONValue& expected)
{
    if (expected.is_null()) {
        return std::holds_alternative<std::monostate>(value);
    }
    if (expected.is_number()) {
        return std::holds_alternative<double>(value) && std::get<double>(value) == expected.to_double();
    }
    if (expected.is_object()) {
        if (!std::holds_alternative<std::chrono::sys_time<std::chrono::microseconds>>(value)) {
            return false;
        }
        return std::format("{:%Y-%m-%dT%H:%M:%S}", std::get<std::chrono::sys_time<std::chrono::microseconds>>(value)) == expected["utc"].to_std_string();
    }
    return std::holds_alternative<std::string>(value) && std::get<std::string>(value) == expected.to_std_string();
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIoBidsParticipants
 *
 * @brief Tests read_participants() against MNE-BIDS.
 */
class TestIoBidsParticipants
{
public:
    void testParticipants();
    void testLocalTime();
    void testRefused();
};

//=============================================================================================================

void TestIoBidsParticipants::testParticipants()
{
    const JSONDocument oracle = read_oracle();
    const Expected<std::map<std::string, BIDSParticipant, std::less<>>> participants = read_participants(data_file("participants.tsv"));
    MNE_VERIFY2(participants.has_value(), participants ? "" : participants.error().what());
    const JSONObject& expected = oracle["participants"].to_object();
    MNE_COMPARE(participants->size(), expected.size());
    int differ = 0;
    int compared = 0;
    for (const auto& [subject, columns] : expected) {
        const auto found = participants->find(subject);
        if (found == participants->end()) {
            std::printf("no subject %s\n", subject.c_str());
            ++differ;
            continue;
        }
        for (const auto& [column, value] : columns.to_object()) {
            const auto cell = found->second.find(column);
            const bool ok = cell != found->second.end() && same(cell->second, value);
            if (!ok) {
                std::printf("sub-%s %s differs\n", subject.c_str(), column.c_str());
            }
            differ += ok ? 0 : 1;
            ++compared;
        }
    }
    std::printf("%zu participants, %d values compared, %d differ\n", participants->size(), compared, differ);
    MNE_COMPARE(differ, 0);
    MNE_COMPARE(compared, 32);
}

//=============================================================================================================

void TestIoBidsParticipants::testLocalTime()
{
    // 2021-06-15 08:30:00 without a time zone is the local time of this computer (mktime), plus its microseconds
    const TemporaryDirectory directory("participants");
    const std::filesystem::path tsv = directory.path() / "participants.tsv";
    {
        std::ofstream out(tsv, std::ios::binary);
        out << "participant_id\tacq_time\nsub-05\t2021-06-15T08:30:00.25\n";
    }
    std::tm local{};
    local.tm_year = 121;
    local.tm_mon = 5;
    local.tm_mday = 15;
    local.tm_hour = 8;
    local.tm_min = 30;
    local.tm_isdst = -1;
    const auto expected = std::chrono::sys_time<std::chrono::microseconds>(std::chrono::seconds(std::mktime(&local))) + std::chrono::microseconds(250000);
    const auto participants = read_participants(tsv).value();
    MNE_VERIFY(std::get<std::chrono::sys_time<std::chrono::microseconds>>(participants.at("05").at("acq_time")) == expected);
}

//=============================================================================================================

void TestIoBidsParticipants::testRefused()
{
    MNE_COMPARE(read_participants(data_file("missing.tsv")).error().code, ErrorCode::Io);
    MNE_COMPARE(read_participants(data_file("participants_oracle.json")).error().code, ErrorCode::Format);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestIoBidsParticipants, MNE_TEST(testParticipants), MNE_TEST(testLocalTime), MNE_TEST(testRefused))
