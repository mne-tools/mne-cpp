//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_api_registry.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     May, 2026
 * @brief    Validates invariants of doc/api_registry.json:
 *             1. JSON is well-formed and has a `classes` array.
 *             2. Every `header` path exists under `src/libs/mne/`.
 *             3. Every `test` directory (when not null) exists under `src/tests/`.
 *             4. No entry carries the retired Skigen port fields `skigen_candidate` and `skigen_target`.
 *
 *           The repository root is the source tree the test was configured from (MNE_REPO_ROOT),
 *           so the test also runs when BINARY_OUTPUT_DIRECTORY is outside the repository.
 */
//=============================================================================================================

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>

//=============================================================================================================

class TestApiRegistry
{
private:
    std::string m_repoRoot;
    mne::JSONDocument m_registry;

    bool discoverRepoRoot()
    {
        // The source tree this test was configured from; the binary may be written anywhere.
        m_repoRoot = std::string(MNE_REPO_ROOT);
        return std::filesystem::exists(mne::path_from_utf8(m_repoRoot + "/doc/api_registry.json"));
    }

    bool loadRegistry()
    {
        const std::string regPath = m_repoRoot + "/doc/api_registry.json";
        const mne::Expected<std::string> data = mne::read_text_file(mne::path_from_utf8(regPath));
        if (!data) {
            mne::Log::warning("Failed to open registry: {}", regPath);
            return false;
        }

        mne::JSONParseError err{};
        m_registry = mne::JSONDocument::from_json(*data, &err);
        if (err.error != mne::JSONParseError::NoError) {
            mne::Log::warning("JSON parse error: {} at offset {}", err.error_string(), err.offset);
            return false;
        }
        return true;
    }

public:
    void initTestCase()
    {
        MNE_VERIFY2(discoverRepoRoot(), "Could not locate mne-cpp repo root");
        mne::Log::debug("Repo root: {}", m_repoRoot);
        MNE_VERIFY2(loadRegistry(), "Failed to load doc/api_registry.json");
    }

    void testJsonWellFormed()
    {
        MNE_VERIFY(m_registry.is_object());
        const mne::JSONObject& obj = m_registry.object();
        MNE_VERIFY(obj.contains("classes"));
        MNE_VERIFY(obj.value("classes").is_array());
    }

    void testHeaderPathsExist()
    {
        const mne::JSONArray& classes = m_registry.object().value("classes").to_array();
        int missing = 0;
        for (const mne::JSONValue& val : classes) {
            if (!val.is_object())
                continue;
            const mne::JSONObject& cls = val.to_object();
            if (!cls.contains("header"))
                continue;
            const std::string headerRel(cls.value("header").to_string());
            const std::string headerFull = m_repoRoot + "/src/libs/mne/" + headerRel;
            if (!std::filesystem::exists(mne::path_from_utf8(headerFull))) {
                mne::Log::warning("Missing header: {} (class: {} )", headerRel, cls.value("name").to_string());
                ++missing;
            }
        }
        MNE_COMPARE(missing, 0);
    }

    void testTestDirectoriesExist()
    {
        const mne::JSONArray& classes = m_registry.object().value("classes").to_array();
        int missing = 0;
        for (const mne::JSONValue& val : classes) {
            if (!val.is_object())
                continue;
            const mne::JSONObject& cls = val.to_object();
            const mne::JSONValue& tv = cls.value("test");
            if (tv.is_null() || tv.to_string().empty())
                continue;
            const std::string testName(tv.to_string());
            const std::string testDir = m_repoRoot + "/src/tests/" + testName;
            if (!std::filesystem::is_directory(mne::path_from_utf8(testDir))) {
                mne::Log::warning("Missing test directory: {} (class: {} )", testName, cls.value("name").to_string());
                ++missing;
            }
        }
        MNE_COMPARE(missing, 0);
    }

    void testNoRetiredSkigenFields()
    {
        const mne::JSONArray& classes = m_registry.object().value("classes").to_array();
        int retired = 0;
        for (const mne::JSONValue& val : classes) {
            const mne::JSONObject& cls = val.to_object();
            for (const char* field : {"skigen_candidate", "skigen_target"}) {
                if (cls.contains(field)) {
                    mne::Log::warning("{} carries the retired field {}", cls.value("name").to_string(), field);
                    ++retired;
                }
            }
        }
        MNE_COMPARE(retired, 0);
    }
};

MNE_TEST_MAIN(TestApiRegistry, MNE_TEST(testJsonWellFormed), MNE_TEST(testHeaderPathsExist), MNE_TEST(testTestDirectoriesExist), MNE_TEST(testNoRetiredSkigenFields))
