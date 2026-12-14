//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_bids_copyfile_mef.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    copyfile_mef() against mne_bids.copyfiles.copyfile_mef.
 *
 * The expected copy was generated with MNE-BIDS 0.21.0 and MNE-Python 1.13.2 (data/make_copyfile_mef_oracle.py,
 * copyfile_mef_oracle.json): mne_bids.copyfiles.copyfile_mef of a read-only MEF3 session directory (data/ieeg.mefd,
 * channel and segment directories with small stand-in files) into a directory two levels below an existing one. Every
 * directory and file of the copy (path, size, SHA-256) and, on POSIX, the permissions MNE-BIDS gives them are compared.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/io/bids/bids_copyfiles.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
namespace fs = std::filesystem;

namespace
{

fs::path data_file(const char* name)
{
    return fs::path(COPYFILE_MEF_DATA_DIR) / name;
}

JSONDocument read_oracle()
{
    std::ifstream in(data_file("copyfile_mef_oracle.json"));
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

std::string sha256_of(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return to_hex(SHA256::hash(bytes));
}

/** Read-only (or writable again) permissions for a directory tree, as the generator sets them on the source. */
void set_read_only(const fs::path& root, bool readOnly)
{
    std::vector<fs::path> paths{root};
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root)) {
        paths.push_back(entry.path());
    }
    // Directories last when locking, first when unlocking
    std::ranges::stable_sort(paths, [readOnly](const fs::path& a, const fs::path& b) { return readOnly ? a.native().size() > b.native().size() : a.native().size() < b.native().size(); });
    for (const fs::path& path : paths) {
        const bool directory = fs::is_directory(path);
        fs::permissions(path, readOnly ? (directory ? fs::perms(0555) : fs::perms(0444)) : (directory ? fs::perms(0755) : fs::perms(0644)), fs::perm_options::replace);
    }
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIoBidsCopyfileMef
 *
 * @brief Tests copyfile_mef() against MNE-BIDS.
 */
class TestIoBidsCopyfileMef
{
public:
    void testCopy();
    void testRefused();
};

//=============================================================================================================

void TestIoBidsCopyfileMef::testCopy()
{
    const JSONDocument oracle = read_oracle();
    const TemporaryDirectory work("copyfile_mef");
    const fs::path source = work.path() / "ieeg.mefd";
    fs::copy(data_file("ieeg.mefd"), source, fs::copy_options::recursive);
    set_read_only(source, true);
    const fs::path dest = work.path() / "bids" / "sub-01" / "ieeg" / "sub-01_task-rest_ieeg.mefd";
    const Expected<void> copied = copyfile_mef(source, dest);
    set_read_only(source, false);
    MNE_VERIFY2(copied.has_value(), copied ? "" : copied.error().what());

    std::vector<fs::path> entries;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(dest)) {
        entries.push_back(entry.path());
    }
    std::ranges::sort(entries, {}, [&dest](const fs::path& path) { return fs::relative(path, dest).generic_string(); });
    const JSONArray& expected = oracle["copy"].to_array();
    MNE_COMPARE(entries.size(), expected.size());
    int differ = 0;
    for (std::size_t k = 0; k < expected.size() && k < entries.size(); ++k) {
        const JSONValue& want = expected.at(k);
        const fs::path& path = entries[k];
        bool same = fs::relative(path, dest).generic_string() == want["path"].to_std_string() && fs::is_directory(path) == want["directory"].to_bool();
        if (!want["directory"].to_bool()) {
            same = same && static_cast<std::int64_t>(fs::file_size(path)) == want["size"].to_integer() && sha256_of(path) == want["sha256"].to_std_string();
        }
#ifndef _WIN32
        same = same && std::format("0o{:o}", static_cast<unsigned>(fs::status(path).permissions() & fs::perms::mask)) == want["mode"].to_std_string();
#endif
        if (!same) {
            std::printf("%s differs\n", want["path"].to_std_string().c_str());
            ++differ;
        }
    }
#ifndef _WIN32
    MNE_COMPARE(std::format("0o{:o}", static_cast<unsigned>(fs::status(dest).permissions() & fs::perms::mask)), oracle["root_mode"].to_std_string());
#endif
    std::printf("%zu directories and files copied, %d differ from MNE-BIDS\n", entries.size(), differ);
    MNE_COMPARE(differ, 0);
}

//=============================================================================================================

void TestIoBidsCopyfileMef::testRefused()
{
    const TemporaryDirectory work("copyfile_mef");
    // The copy exists already; the source is no directory
    MNE_COMPARE(copyfile_mef(data_file("ieeg.mefd"), work.path()).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(copyfile_mef(data_file("copyfile_mef_oracle.json"), work.path() / "copy.mefd").error().code, ErrorCode::InvalidArgument);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestIoBidsCopyfileMef, MNE_TEST(testCopy), MNE_TEST(testRefused))
