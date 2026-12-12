//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_show_fiff.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Integration tests for the mne_show_fiff CLI tool.
 *           Runs the tool binary against sample FIFF files and validates
 *           that expected FIFF block/tag names appear in the output, and
 *           checks the --json block tree, values and error objects.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/process.h>
#include <mne/base/json.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <filesystem>
#include <cstdint>
#include <vector>
#include <utility>
#include <optional>
#include <chrono>
#include <string_view>

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestToolShowFiff
{
private:
    std::string m_sToolPath;
    std::string m_sResourcePath;

    std::string runTool(const mne::StringList& args, int timeoutMs = 10000)
    {
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(timeoutMs);
        const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sToolPath), args, options);
        return proc.std_out + proc.std_err;
    }

    /** Runs the tool with @p args; @p out and @p err get what it wrote. @return Its exit code, -1 if it did not end. */
    int runJson(const mne::StringList& args, mne::JSONObject& out, mne::JSONObject& err, const std::vector<std::pair<std::string, std::string>>& environment = {})
    {
        mne::ProcessOptions options;
        options.environment = environment;
        options.timeout = std::chrono::milliseconds(30000);
        const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sToolPath), args, options);
        if (!proc.started || proc.timed_out || proc.crashed) {
            return -1;
        }
        out = mne::JSONDocument::from_json(proc.std_out).object();
        // The error object is the last line on standard error
        const mne::StringList errLines = mne::split(mne::trimmed(proc.std_err), '\n');
        err = mne::JSONDocument::from_json(errLines.empty() ? std::string() : errLines.back()).object();
        return proc.exit_code;
    }

    /** @return The first block @p id below @p parent, depth first, or an empty object. */
    static mne::JSONObject findBlock(const mne::JSONObject& parent, int id)
    {
        for (const mne::JSONValue& child : parent["blocks"].to_array()) {
            if (child.to_object()["block"].to_int() == id) {
                return child.to_object();
            }
            if (const mne::JSONObject found = findBlock(child.to_object(), id); !found.empty()) {
                return found;
            }
        }
        return {};
    }

    /** @return The first run of tags of @p kind in @p block, or an empty object. */
    static mne::JSONObject findTags(const mne::JSONObject& block, int kind)
    {
        for (const mne::JSONValue& run : block["tags"].to_array()) {
            if (run.to_object()["kind"].to_int() == kind) {
                return run.to_object();
            }
        }
        return {};
    }

    /** @return The number of tags in @p block and its blocks, each block counting its start and end. */
    static std::int64_t countEntries(const mne::JSONObject& block)
    {
        std::int64_t entries = 0;
        for (const mne::JSONValue& run : block["tags"].to_array()) {
            entries += run.to_object()["count"].to_integer();
        }
        for (const mne::JSONValue& child : block["blocks"].to_array()) {
            entries += 2 + countEntries(child.to_object());
        }
        return entries;
    }

public:
    void initTestCase()
    {
        std::string binDir = mne::utf8_from_path(mne::executable_dir());
        // Tests live in out/<config>/tests/, tools in out/<config>/bin/
        m_sToolPath = binDir + "/../bin/mne_show_fiff";
#ifdef _WIN32
        m_sToolPath += ".exe";
#endif
        m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";

        if (!std::filesystem::exists(mne::path_from_utf8(m_sToolPath))) {
            MNE_SKIP("mne_show_fiff binary not found — build tools first");
        }
    }

    //=========================================================================================================
    // Test: running with no arguments prints usage/help (exit code != 0 is fine)
    //=========================================================================================================

    void testNoArgs()
    {
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(5000);
        const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sToolPath), mne::StringList{}, options);
        std::string output = proc.std_out + proc.std_err;

        // Should mention usage or the tool name
        MNE_VERIFY(mne::to_lower(output).contains("show_fiff") ||
                   mne::to_lower(output).contains("usage") ||
                   mne::to_lower(output).contains("file"));
    }

    //=========================================================================================================
    // Test: show_fiff on a raw FIFF file should list measurement blocks
    //=========================================================================================================

    void testShowRawFiff()
    {
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile))) {
            MNE_SKIP("sample_audvis_trunc_raw.fif not available");
        }

        std::string output = runTool({rawFile});

        // Output should contain FIFF block names
        MNE_VERIFY(mne::to_lower(output).contains("meas") ||
                   mne::to_lower(output).contains("fiff_block") ||
                   mne::to_lower(output).contains("raw"));

        // Should mention channel info or nchan
        MNE_VERIFY(mne::to_lower(output).contains("ch_info") ||
                   mne::to_lower(output).contains("nchan") ||
                   mne::to_lower(output).contains("fiff_nchan") ||
                   mne::to_lower(output).contains("meg"));
    }

    //=========================================================================================================
    // Test: show_fiff on covariance file
    //=========================================================================================================

    void testShowCovFiff()
    {
        std::string covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(covFile))) {
            MNE_SKIP("sample_audvis-cov.fif not available");
        }

        std::string output = runTool({covFile});
        // Should contain covariance-related tags
        MNE_VERIFY(mne::to_lower(output).contains("cov") ||
                   mne::to_lower(output).contains("noise"));
    }

    //=========================================================================================================
    // Test: show_fiff on BEM file
    //=========================================================================================================

    void testShowBemFiff()
    {
        std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile))) {
            MNE_SKIP("sample-5120-bem.fif not available");
        }

        std::string output = runTool({bemFile});
        // Should contain BEM-related tags
        MNE_VERIFY(mne::to_lower(output).contains("bem") ||
                   mne::to_lower(output).contains("surf") ||
                   mne::to_lower(output).contains("surface"));
    }

    //=========================================================================================================
    // Test: show_fiff on source space file
    //=========================================================================================================

    void testShowSourceSpaceFiff()
    {
        std::string srcFile = m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(srcFile))) {
            MNE_SKIP("sample-oct-6-src.fif not available");
        }

        std::string output = runTool({srcFile});
        MNE_VERIFY(mne::to_lower(output).contains("source") ||
                   mne::to_lower(output).contains("src"));
    }

    //=========================================================================================================
    // Test: --blocks mode shows tree structure
    //=========================================================================================================

    void testBlocksMode()
    {
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile))) {
            MNE_SKIP("sample_audvis_trunc_raw.fif not available");
        }

        std::string output = runTool({"--in", rawFile, "--blocks"});
        // Block mode should show tree-like block structure
        MNE_VERIFY(!output.empty());
        // Should contain measurement block indicators
        MNE_VERIFY(mne::to_lower(output).contains("meas") ||
                   mne::to_lower(output).contains("block") ||
                   mne::to_lower(output).contains("root"));
    }

    //=========================================================================================================
    // Test: --verbose mode produces more output than terse
    //=========================================================================================================

    void testVerboseMode()
    {
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile))) {
            MNE_SKIP("sample_audvis_trunc_raw.fif not available");
        }

        std::string terseOutput = runTool({"--in", rawFile});
        std::string verboseOutput = runTool({"--in", rawFile, "--verbose"});

        // Verbose should produce at least as much output
        MNE_VERIFY(verboseOutput.length() >= terseOutput.length());
    }

    //=========================================================================================================
    // Test: --tag mode to show specific tag numbers (exercises mne_fiff_exp_set lookup)
    //=========================================================================================================

    void testTagMode()
    {
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile))) {
            MNE_SKIP("sample_audvis_trunc_raw.fif not available");
        }

        // Tag 100 = FIFF_BLOCK_START, Tag 200 = FIFF_NCHAN — common tags
        std::string output = runTool({"--in", rawFile, "--tag", "100", "--tag", "200"});
        // Should produce some filtered output
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // Test: show_fiff on forward solution file
    //=========================================================================================================

    void testShowForwardSolutionFiff()
    {
        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile))) {
            MNE_SKIP("forward solution file not available");
        }

        std::string output = runTool({"--in", fwdFile, "--verbose"});
        MNE_VERIFY(!output.empty());
        // Forward solution should contain forward-related tags
        MNE_VERIFY(mne::to_lower(output).contains("forward") ||
                   mne::to_lower(output).contains("fwd") ||
                   mne::to_lower(output).contains("source") ||
                   mne::to_lower(output).contains("mne"));
    }

    //=========================================================================================================
    // Test: show_fiff on averaged data file
    //=========================================================================================================

    void testShowAveragedFiff()
    {
        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile))) {
            MNE_SKIP("sample_audvis-ave.fif not available");
        }

        std::string output = runTool({"--in", aveFile, "--verbose"});
        MNE_VERIFY(!output.empty());
        // Averaged data should contain evoked-related info
        MNE_VERIFY(mne::to_lower(output).contains("evoked") ||
                   mne::to_lower(output).contains("average") ||
                   mne::to_lower(output).contains("meas") ||
                   mne::to_lower(output).contains("nave"));
    }

    //=========================================================================================================
    // Test: show_fiff on coordinate transform file
    //=========================================================================================================

    void testShowTransformFiff()
    {
        std::string transFile = m_sResourcePath + "Result/icp-trans.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(transFile))) {
            MNE_SKIP("icp-trans.fif not available");
        }

        std::string output = runTool({"--in", transFile, "--verbose"});
        MNE_VERIFY(!output.empty());
        MNE_VERIFY(mne::to_lower(output).contains("coord") ||
                   mne::to_lower(output).contains("trans"));
    }

    //=========================================================================================================
    // Test: --indent option exercises indentation formatting code
    //=========================================================================================================

    void testIndentOption()
    {
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile))) {
            MNE_SKIP("sample_audvis_trunc_raw.fif not available");
        }

        std::string output = runTool({"--in", rawFile, "--indent", "4"});
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // Test: --long option for full string output
    //=========================================================================================================

    void testLongStrings()
    {
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile))) {
            MNE_SKIP("sample_audvis_trunc_raw.fif not available");
        }

        std::string output = runTool({"--in", rawFile, "--verbose", "--long"});
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // Test: show_fiff on BEM solution file (exercises different FIFF block types)
    //=========================================================================================================

    void testShowBemSolutionFiff()
    {
        std::string bemSolFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem-sol.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemSolFile))) {
            MNE_SKIP("sample-5120-bem-sol.fif not available");
        }

        std::string output = runTool({"--in", bemSolFile, "--verbose"});
        MNE_VERIFY(!output.empty());
        // BEM solution should have solver-related info
        MNE_VERIFY(mne::to_lower(output).contains("bem") ||
                   mne::to_lower(output).contains("surf") ||
                   mne::to_lower(output).contains("sol"));
    }

    //=========================================================================================================
    // Test: --json lists the block tree with runs of tags, as mne.io.show_fiff lists them
    //=========================================================================================================

    void testJsonContents()
    {
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile))) {
            MNE_SKIP("sample_audvis_trunc_raw.fif not available");
        }
        mne::JSONObject out;
        mne::JSONObject err;
        MNE_COMPARE(runJson({"--in", rawFile, "--json"}, out, err), 0);
        MNE_COMPARE(out["file"].to_std_string(), rawFile);
        // Every entry of the directory but the end of directory is a tag or a block start or end
        MNE_COMPARE(countEntries(out), out["entries"].to_integer() - 1);

        const mne::JSONArray top = out["tags"].to_array();
        MNE_COMPARE(top.size(), 4);
        MNE_COMPARE(top[0].to_object()["kind"].to_int(), 100);
        MNE_COMPARE(top[0].to_object()["name"].to_std_string(), std::string("file ID"));

        const mne::JSONArray blocks = out["blocks"].to_array();
        MNE_COMPARE(blocks.size(), 1);
        MNE_COMPARE(blocks[0].to_object()["block"].to_int(), 100);
        MNE_COMPARE(blocks[0].to_object()["name"].to_std_string(), std::string("measurement"));
        const mne::JSONObject info = findBlock(out, 101);
        MNE_COMPARE(info["name"].to_std_string(), std::string("meas. info"));
        const mne::JSONObject chs = findTags(info, 203);
        MNE_COMPARE(chs["count"].to_int(), 376);
        MNE_COMPARE(chs["bytes"].to_int(), 376 * 96);
        MNE_VERIFY(!chs.contains("value"));
        MNE_COMPARE(findTags(findBlock(out, 107), 213)["count"].to_int(), 146);
        MNE_COMPARE(findBlock(findBlock(out, 108), 110)["tags"].to_array().size(), 4);
        MNE_COMPARE(findBlock(out, 313)["blocks"].to_array().size(), 4);
    }

    //=========================================================================================================
    // Test: --json --verbose lists every tag with the value of single numbers and texts
    //=========================================================================================================

    void testJsonVerboseValues()
    {
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile))) {
            MNE_SKIP("sample_audvis_trunc_raw.fif not available");
        }
        mne::JSONObject out;
        mne::JSONObject err;
        MNE_COMPARE(runJson({"--in", rawFile, "--json", "--verbose"}, out, err), 0);
        const mne::JSONObject info = findBlock(out, 101);
        MNE_COMPARE(findTags(info, 200)["value"].to_int(), 376);
        MNE_COMPARE(findTags(info, 201)["value"].to_double(), double(300.3075f));
        MNE_COMPARE(findTags(info, 219)["value"].to_double(), 80.0);
        // Not merged: each channel is its own entry, without a value
        MNE_COMPARE(findTags(info, 203)["count"].to_int(), 1);
        MNE_VERIFY(!findTags(info, 203).contains("value"));
        // Two ints are no single number
        MNE_VERIFY(!findTags(info, 204).contains("value"));
        MNE_COMPARE(findTags(findBlock(out, 108), 113)["value"].to_std_string(), std::string("hpi_psd 1.0"));
        // A matrix has no value
        const mne::JSONObject item = findBlock(out, 314);
        MNE_VERIFY(!findTags(item, 3415).contains("value"));
        MNE_COMPARE(findTags(item, 233)["value"].to_std_string(), std::string("PCA-v1"));
        // The 917 characters of the channel names are cut after 80 unless --long
        const std::string names = findTags(item, 3417)["value"].to_std_string();
        MNE_COMPARE(names.size(), 83);
        MNE_VERIFY(names.starts_with("MEG 0111:MEG 0121:"));
        MNE_VERIFY(names.ends_with("..."));

        MNE_COMPARE(runJson({"--in", rawFile, "--json", "--verbose", "--long"}, out, err), 0);
        MNE_COMPARE(findTags(findBlock(out, 314), 3417)["value"].to_std_string().size(), 917);
    }

    //=========================================================================================================
    // Test: --json --blocks drops the tags, --json --tag keeps only those kinds
    //=========================================================================================================

    void testJsonBlocksAndTags()
    {
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile))) {
            MNE_SKIP("sample_audvis_trunc_raw.fif not available");
        }
        mne::JSONObject out;
        mne::JSONObject err;
        MNE_COMPARE(runJson({"--in", rawFile, "--json", "--blocks"}, out, err), 0);
        MNE_VERIFY(out["tags"].to_array().empty());
        MNE_VERIFY(findBlock(out, 101)["tags"].to_array().empty());
        MNE_COMPARE(findBlock(out, 313)["blocks"].to_array().size(), 4);
        MNE_COMPARE(findBlock(out, 102)["name"].to_std_string(), std::string("raw data"));

        MNE_COMPARE(runJson({"--in", rawFile, "--json", "--tag", "200", "--tag", "300"}, out, err), 0);
        MNE_VERIFY(out["tags"].to_array().empty());
        const mne::JSONArray infoTags = findBlock(out, 101)["tags"].to_array();
        MNE_COMPARE(infoTags.size(), 1);
        MNE_COMPARE(infoTags[0].to_object()["kind"].to_int(), 200);
        const mne::JSONArray rawTags = findBlock(out, 102)["tags"].to_array();
        MNE_COMPARE(rawTags.size(), 1);
        MNE_COMPARE(rawTags[0].to_object()["kind"].to_int(), 300);
        MNE_COMPARE(rawTags[0].to_object()["count"].to_int(), 2);
    }

    //=========================================================================================================
    // Test: --json --verbose gives a single int date as text, a single double, texts with a newline, unknown kinds
    //=========================================================================================================

    void testJsonScalarValues()
    {
        mne::TemporaryDirectory dir;
        const std::string path = mne::utf8_from_path(dir.file_path("values.fif"));
        {
            auto stream = mne::FIFFStream::start_file(path);
            MNE_VERIFY(stream);
            stream->start_block(FIFFB_MEAS);
            stream->start_block(FIFFB_MEAS_INFO);
            // The measurement date of the sample data, 2002-12-03 19:01:10 UTC
            const mne::fiff_int_t date = 1038942070;
            stream->write_int(FIFF_MEAS_DATE, &date);
            const double sfreq = 1000.5;
            stream->write_double(FIFF_SFREQ, &sfreq);
            const double pair[] = {1.0, 2.0};
            stream->write_double(FIFF_HIGHPASS, pair, 2);
            stream->write_string(FIFF_COMMENT, "first line\nsecond line");
            const mne::fiff_int_t unknown = 5;
            stream->write_int(31999, &unknown);
            stream->end_block(FIFFB_MEAS_INFO);
            stream->end_block(FIFFB_MEAS);
            stream->end_file();
        }
        // The date is local time, as MNE-C prints it
        const std::vector<std::pair<std::string, std::string>> environment{{"TZ", "UTC0"}};
        mne::JSONObject out;
        mne::JSONObject err;
        MNE_COMPARE(runJson({"--in", path, "--json", "--verbose"}, out, err, environment), 0);
        const mne::JSONObject info = findBlock(out, FIFFB_MEAS_INFO);
        MNE_COMPARE(findTags(info, FIFF_MEAS_DATE)["value"].to_std_string(), std::string("Tue Dec 3 19:01:10 2002"));
        MNE_COMPARE(findTags(info, FIFF_SFREQ)["value"].to_double(), 1000.5);
        MNE_COMPARE(findTags(info, FIFF_SFREQ)["type"].to_int(), 5);
        MNE_VERIFY(!findTags(info, FIFF_HIGHPASS).contains("value"));
        MNE_COMPARE(findTags(info, FIFF_HIGHPASS)["bytes"].to_int(), 16);
        // Like MNE-C, a text loses its newline and the character after it
        MNE_COMPARE(findTags(info, FIFF_COMMENT)["value"].to_std_string(), std::string("first lineecond line"));
        const mne::JSONObject unknownTag = findTags(info, 31999);
        MNE_COMPARE(unknownTag["name"].to_std_string(), std::string("Not explained"));
        MNE_COMPARE(unknownTag["value"].to_int(), 5);
    }

    //=========================================================================================================
    // Test: a file cut short still lists the blocks it opened
    //=========================================================================================================

    void testJsonFileCutShort()
    {
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile))) {
            MNE_SKIP("sample_audvis_trunc_raw.fif not available");
        }
        mne::TemporaryDirectory dir;
        const std::string cut = mne::utf8_from_path(dir.file_path("cut_raw.fif"));
        {
            const std::optional<std::string> in = mne::test::read_file(rawFile);
            MNE_VERIFY(in.has_value());
            MNE_VERIFY(mne::test::write_file(cut, std::string_view(*in).substr(0, 30000)));
        }
        mne::JSONObject out;
        mne::JSONObject err;
        MNE_COMPARE(runJson({"--in", cut, "--json"}, out, err), 0);
        // The cut falls into the first HPI epoch: the HPI result block is whole, the coil has its number only
        MNE_COMPARE(out["blocks"].to_array().size(), 1);
        MNE_COMPARE(findBlock(out, 109)["tags"].to_array().size(), 9);
        const mne::JSONArray coil = findBlock(findBlock(out, 108), 110)["tags"].to_array();
        MNE_COMPARE(coil.size(), 1);
        MNE_COMPARE(coil[0].to_object()["kind"].to_int(), 245);
        MNE_VERIFY(findBlock(out, 102).empty());
        // Measurement, measurement info, HPI measurement and HPI coil were never closed
        MNE_COMPARE(countEntries(out), out["entries"].to_integer() - 1 + 4);
    }

    //=========================================================================================================
    // Test: with --json, errors are JSON objects on standard error
    //=========================================================================================================

    void testJsonErrors()
    {
        mne::JSONObject out;
        mne::JSONObject err;
        MNE_COMPARE(runJson({"--json"}, out, err), 1);
        MNE_VERIFY(out.empty());
        MNE_COMPARE(err["type"].to_std_string(), std::string("error"));
        MNE_COMPARE(err["code"].to_std_string(), std::string("usage"));
        MNE_COMPARE(err["exit_code"].to_int(), 1);
        MNE_VERIFY(err["message"].to_std_string().contains("--in"));

        MNE_COMPARE(runJson({"--json", "--in", "/no/such/file.fif"}, out, err), 1);
        MNE_VERIFY(out.empty());
        MNE_COMPARE(err["code"].to_std_string(), std::string("format"));
        MNE_VERIFY(err["message"].to_std_string().contains("/no/such/file.fif"));

        MNE_COMPARE(runJson({"--json", "--in", "a.fif", "extra"}, out, err), 1);
        MNE_COMPARE(err["code"].to_std_string(), std::string("usage"));
        MNE_VERIFY(err["message"].to_std_string().contains("extra"));
        MNE_VERIFY(!err["hint"].to_std_string().empty());

        MNE_COMPARE(runJson({"--json", "--in", "a.fif", "--indent", "wide"}, out, err), 1);
        MNE_COMPARE(err["code"].to_std_string(), std::string("usage"));
        MNE_VERIFY(err["message"].to_std_string().contains("wide"));

        MNE_COMPARE(runJson({"--json", "--in", "a.fif", "--tag", "x1"}, out, err), 1);
        MNE_COMPARE(err["code"].to_std_string(), std::string("usage"));
        MNE_VERIFY(err["message"].to_std_string().contains("x1"));
    }
};

MNE_TEST_MAIN(TestToolShowFiff, MNE_TEST(testNoArgs), MNE_TEST(testShowRawFiff), MNE_TEST(testShowCovFiff), MNE_TEST(testShowBemFiff), MNE_TEST(testShowSourceSpaceFiff), MNE_TEST(testBlocksMode), MNE_TEST(testVerboseMode), MNE_TEST(testTagMode), MNE_TEST(testShowForwardSolutionFiff), MNE_TEST(testShowAveragedFiff), MNE_TEST(testShowTransformFiff), MNE_TEST(testIndentOption), MNE_TEST(testLongStrings), MNE_TEST(testShowBemSolutionFiff), MNE_TEST(testJsonContents), MNE_TEST(testJsonVerboseValues), MNE_TEST(testJsonBlocksAndTags), MNE_TEST(testJsonScalarValues), MNE_TEST(testJsonFileCutShort), MNE_TEST(testJsonErrors))
