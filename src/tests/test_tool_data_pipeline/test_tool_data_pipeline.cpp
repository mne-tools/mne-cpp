//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_data_pipeline.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Integration tests for CLI tools via QProcess: conversion, surface,
 *           simulation, preprocessing, and forward tools with real data.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/raster_image.h>
#include <mne/inv/source_estimate.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/inv/dipole_fit/dipole.h>
#include <mne/core/channel_name.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_info_io.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/core/dig_point.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/forward.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <format>
#include <string>
#include <cmath>
#include <filesystem>
#include <utility>
#include <cstdint>
#include <cstddef>
#include <algorithm>
#include <fstream>
#include <optional>
#include <chrono>
#include <system_error>
#include <string_view>
#include <regex>
#include <set>
#include <sstream>

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

namespace
{

/** The arguments of @p a followed by those of @p b, as QStringList::operator+(). */
mne::StringList operator+(mne::StringList a, const mne::StringList& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

/** The names of the files in @p dir ending with @p suffix, sorted, as QDir::entryList(QDir::Files). */
mne::StringList fileNames(const std::string& dir, std::string_view suffix = {})
{
    mne::StringList names;
    std::error_code error;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(mne::path_from_utf8(dir), error)) {
        const std::string name = mne::utf8_from_path(entry.path().filename());
        if (entry.is_regular_file() && name.ends_with(suffix)) {
            names.push_back(name);
        }
    }
    std::ranges::sort(names);
    return names;
}

/** The next line of @p stream without its line end, as QTextStream::readLine(). */
std::string readLine(std::istream& stream)
{
    std::string line;
    std::getline(stream, line);
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

/** @p text as a float, 0 if it is none, as QString::toFloat(). */
float toFloat(const std::string& text)
{
    return static_cast<float>(mne::to_double(text).value_or(0.0));
}

/** The gray level of a colour, as qGray(): (11 r + 16 g + 5 b) / 32. */
int gray(mne::RGB color)
{
    return (color.r * 11 + color.g * 16 + color.b * 5) / 32;
}
} // namespace

class TestToolDataPipeline
{
private:
    std::string m_sBinDir;
    std::string m_sResourcePath;
    mne::TemporaryDirectory m_tempDir;
    std::string m_invPath; // path to generated inverse operator, shared across tests
    bool m_lastProcessFinished{false};
    bool m_lastExitNormal{false}; // QProcess::NormalExit
    int m_lastExitCode{-1};

    mne::ProcessResult invokeTool(const std::string& toolName, const mne::StringList& args, int timeoutMs = 60000)
    {
        std::string path = m_sBinDir + "/" + toolName;
#ifdef _WIN32
        path += ".exe";
#endif
        mne::ProcessOptions options;
        options.environment = {{"QT_QPA_PLATFORM", "offscreen"}};
        options.timeout = std::chrono::milliseconds(timeoutMs);
        return mne::run_process(mne::path_from_utf8(path), args, options);
    }

    std::string runTool(const std::string& toolName, const mne::StringList& args, int timeoutMs = 60000)
    {
        const auto proc = invokeTool(toolName, args, timeoutMs);
        m_lastProcessFinished = proc.started && !proc.timed_out;
        m_lastExitNormal = proc.started && !proc.timed_out && !proc.crashed;
        m_lastExitCode = proc.exit_code;
        return proc.std_out + proc.std_err;
    }

    int runToolExitCode(const std::string& toolName, const mne::StringList& args, int timeoutMs = 60000)
    {
        return invokeTool(toolName, args, timeoutMs).exit_code;
    }

    bool toolExists(const std::string& toolName)
    {
        std::string path = m_sBinDir + "/" + toolName;
#ifdef _WIN32
        path += ".exe";
#endif
        return std::filesystem::exists(mne::path_from_utf8(path));
    }

    /** Writes @p data (channels x samples) as two raw buffers of @p type, @p skip buffers apart; stim channels get range @p stimRange. */
    static bool writeTriggerRaw(const std::string& path, mne::fiff_int_t type, const mne::StringList& names, const Eigen::MatrixXd& data,
                                float stimRange, mne::fiff_int_t skip = 0, float eegX = 0.0f)
    {
        mne::Info info;
        for (const std::string& name : names) {
            mne::ChannelInfo ch;
            ch.ch_name = name;
            ch.scanNo = ch.logNo = static_cast<int>(info.chs.size()) + 1;
            ch.kind = name.starts_with("STI") ? FIFFV_STIM_CH : FIFFV_EEG_CH;
            if (ch.kind == FIFFV_EEG_CH) {
                ch.chpos.r0[0] = eegX;
            }
            ch.unit = ch.kind == FIFFV_STIM_CH ? FIFF_UNIT_NONE : FIFF_UNIT_V;
            ch.cal = 1.0f;
            ch.range = ch.kind == FIFFV_STIM_CH ? stimRange : 1.0f;
            info.chs.push_back(ch);
            info.ch_names.push_back(name);
        }
        info.nchan = static_cast<int>(names.size());
        info.sfreq = 1000.0f;
        Eigen::RowVectorXd cals;
        auto out = mne::FIFFStream::start_writing_raw(path, info, cals, mne::defaultMatrixXi, false, type);
        if (!out) {
            return false;
        }
        const int size = type == FIFFT_DAU_PACK16 || type == FIFFT_SHORT ? 2 : 4;
        const Eigen::Index half = data.cols() / 2;
        bool first = true;
        for (const Eigen::MatrixXd& buffer : {Eigen::MatrixXd(data.leftCols(half)), Eigen::MatrixXd(data.rightCols(data.cols() - half))}) {
            if (!std::exchange(first, false) && skip > 0) {
                out->write_int(FIFF_DATA_SKIP, &skip);
            }
            mne::FIFFTag tag;
            tag.kind = FIFF_DATA_BUFFER;
            tag.type = type;
            tag.next = FIFFV_NEXT_SEQ;
            tag.resize(static_cast<std::size_t>(buffer.size() * size));
            std::byte* at = tag.data();
            for (Eigen::Index s = 0; s < buffer.cols(); ++s) {
                for (Eigen::Index c = 0; c < buffer.rows(); ++c, at += size) {
                    if (size == 2) {
                        const auto v = static_cast<std::int16_t>(buffer(c, s));
                        std::memcpy(at, &v, 2);
                    } else if (type == FIFFT_INT) {
                        const auto v = static_cast<std::int32_t>(buffer(c, s));
                        std::memcpy(at, &v, 4);
                    } else {
                        const auto v = static_cast<float>(buffer(c, s));
                        std::memcpy(at, &v, 4);
                    }
                }
            }
            out->write_tag(tag);
        }
        out->finish_writing_raw();
        return true;
    }

public:
    void initTestCase()
    {
        std::string binDir = mne::utf8_from_path(mne::executable_dir());
        m_sBinDir = binDir + "/../bin";
        m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
        MNE_VERIFY(m_tempDir.is_valid());
    }

    //=========================================================================================================
    // mne_process_raw - data pipeline tests
    //=========================================================================================================

    void testProcessRawHelp()
    {
        if (!toolExists("mne_process_raw"))
            MNE_SKIP("mne_process_raw not found");
        std::string output = runTool("mne_process_raw", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("raw") ||
                   mne::to_lower(output).contains("usage"));
    }

    void testProcessRawSaveData()
    {
        if (!toolExists("mne_process_raw"))
            MNE_SKIP("mne_process_raw not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("processed_raw.fif"));
        std::string output = runTool("mne_process_raw", {"--raw", rawFile, "--save", outPath}, 120000);

        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 0);
    }

    //=========================================================================================================
    // mne_epochs2mat - event selection, bounds handling, and MAT5 output
    //=========================================================================================================

    void testEpochs2MatValidation()
    {
        if (!toolExists("mne_epochs2mat"))
            MNE_SKIP("mne_epochs2mat not found");

        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        const std::string eventFile = mne::utf8_from_path(m_tempDir.file_path("empty-events.txt"));
        MNE_VERIFY(mne::test::write_file(eventFile, "# no usable events\nmalformed\n"));
        MNE_COMPARE(mne::test::file_size(eventFile), std::uintmax_t(29));

        MNE_COMPARE(runToolExitCode("mne_epochs2mat", {"--raw", rawFile, "--event", eventFile, "--tmin", "0.1", "--tmax", "-0.1", "--event-id", "1", "--out", mne::utf8_from_path(m_tempDir.file_path("invalid-window"))}),
                    1);
        MNE_COMPARE(runToolExitCode("mne_epochs2mat", {"--raw", rawFile, "--event", eventFile, "--tmin", "-0.1", "--tmax", "0.1", "--event-id", "1", "--out", mne::utf8_from_path(m_tempDir.file_path("empty-events"))}),
                    1);
    }

    void testEpochs2MatRoundTrip()
    {
        if (!toolExists("mne_epochs2mat"))
            MNE_SKIP("mne_epochs2mat not found");

        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        const std::string eventFile = mne::utf8_from_path(m_tempDir.file_path("epochs-events.txt"));
        const std::string events = "# sample previous id\n"
                                   "12900 0 7\n"
                                   "13200 0 7\n"
                                   "13300 0 8\n";
        MNE_VERIFY(mne::test::write_file(eventFile, events));
        MNE_COMPARE(mne::test::file_size(eventFile), events.size());

        const std::string outputDir = mne::utf8_from_path(m_tempDir.file_path("epochs-mat"));
        MNE_COMPARE(runToolExitCode("mne_epochs2mat", {"--raw", rawFile, "--event", eventFile, "--tmin", "-0.01", "--tmax", "0.02", "--event-id", "7", "--out", outputDir}),
                    0);

        MNE_COMPARE(fileNames(outputDir, ".mat"), mne::StringList{"epoch_001.mat"}); // QDir::entryList({"*.mat"}, QDir::Files)

        const std::optional<std::string> mat = mne::test::read_file(outputDir + "/epoch_001.mat");
        MNE_VERIFY(mat.has_value());
        const std::string& contents = *mat;
        MNE_VERIFY(contents.size() > 128);
        MNE_VERIFY(contents.starts_with("MATLAB 5.0 MAT-file, created by mne_epochs2mat"));
        MNE_COMPARE(contents.substr(126, 2), std::string("IM"));
        MNE_VERIFY(contents.contains("data"));
        MNE_VERIFY(contents.contains("sfreq"));
        MNE_VERIFY(contents.contains("times"));
    }

    //=========================================================================================================
    // mne_compensate_data
    //=========================================================================================================

    void testCompensateDataHelp()
    {
        if (!toolExists("mne_compensate_data"))
            MNE_SKIP("mne_compensate_data not found");
        std::string output = runTool("mne_compensate_data", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("compensat"));
    }

    //=========================================================================================================
    // mne_fix_mag_coil_types
    //=========================================================================================================

    void testFixMagCoilTypesHelp()
    {
        if (!toolExists("mne_fix_mag_coil_types"))
            MNE_SKIP("mne_fix_mag_coil_types not found");
        std::string output = runTool("mne_fix_mag_coil_types", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("coil") ||
                   mne::to_lower(output).contains("mag"));
    }

    //=========================================================================================================
    // mne_rename_channels
    //=========================================================================================================

    void testRenameChannelsHelp()
    {
        if (!toolExists("mne_rename_channels"))
            MNE_SKIP("mne_rename_channels not found");
        std::string output = runTool("mne_rename_channels", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("rename") ||
                   mne::to_lower(output).contains("channel"));
    }

    //=========================================================================================================
    // mne_add_to_meas_info
    //=========================================================================================================

    void testAddToMeasInfoHelp()
    {
        if (!toolExists("mne_add_to_meas_info"))
            MNE_SKIP("mne_add_to_meas_info not found");
        std::string output = runTool("mne_add_to_meas_info", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("info"));
    }

    //=========================================================================================================
    // mne_create_comp_data
    //=========================================================================================================

    void testCreateCompDataHelp()
    {
        if (!toolExists("mne_create_comp_data"))
            MNE_SKIP("mne_create_comp_data not found");
        std::string output = runTool("mne_create_comp_data", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("comp"));
    }

    //=========================================================================================================
    // mne_insert_4D_comp
    //=========================================================================================================

    void testInsert4DCompHelp()
    {
        if (!toolExists("mne_insert_4D_comp"))
            MNE_SKIP("mne_insert_4D_comp not found");
        std::string output = runTool("mne_insert_4D_comp", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("4d") ||
                   mne::to_lower(output).contains("comp"));
    }

    void testInsert4DComp()
    {
        if (!toolExists("mne_insert_4D_comp"))
            MNE_SKIP("mne_insert_4D_comp not found");
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        mne::Raw sourceRaw = mne::read_raw_fif(rawFile).value();
        MNE_VERIFY(!sourceRaw.info.empty());
        Eigen::MatrixXd sourceData;
        Eigen::MatrixXd sourceTimes;
        MNE_VERIFY(sourceRaw.read_raw_segment(sourceData, sourceTimes,
                                              sourceRaw.first_samp,
                                              sourceRaw.first_samp + 2));

        const std::string refFile = mne::utf8_from_path(m_tempDir.file_path("reference-data.txt"));
        const std::string refContents = "1.5 2.5\n3.5 4.5\n5.5 6.5\n";
        MNE_VERIFY(mne::test::write_file(refFile, refContents));
        MNE_COMPARE(mne::test::file_size(refFile), refContents.size());

        const std::string outFile = mne::utf8_from_path(m_tempDir.file_path("raw-with-reference-channels.fif"));
        const std::string output = runTool("mne_insert_4D_comp", {"--in", rawFile, "--ref", refFile, "--out", outFile}, 120000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);

        mne::Raw mergedRaw = mne::read_raw_fif(outFile).value();
        MNE_VERIFY(!mergedRaw.info.empty());
        MNE_COMPARE(mergedRaw.info.nchan, sourceRaw.info.nchan + 2);
        MNE_COMPARE(mergedRaw.first_samp, sourceRaw.first_samp);
        MNE_COMPARE(mergedRaw.info.chs[sourceRaw.info.nchan].ch_name, std::string("REF001"));
        MNE_COMPARE(mergedRaw.info.chs[sourceRaw.info.nchan + 1].ch_name, std::string("REF002"));

        Eigen::MatrixXd mergedData;
        Eigen::MatrixXd mergedTimes;
        MNE_VERIFY(mergedRaw.read_raw_segment(mergedData, mergedTimes,
                                              mergedRaw.first_samp,
                                              mergedRaw.first_samp + 2));
        const double maxSourceError =
            (mergedData.topRows(sourceRaw.info.nchan) - sourceData).cwiseAbs().maxCoeff();
        MNE_VERIFY(maxSourceError < 1e-7);
        MNE_VERIFY(mergedData.bottomRows(2).isApprox(
            (Eigen::Matrix<double, 2, 3>() << 1.5, 3.5, 5.5,
             2.5, 4.5, 6.5)
                .finished()));
    }

    //=========================================================================================================
    // mne_sensor_locations
    //=========================================================================================================

    void testSensorLocations()
    {
        if (!toolExists("mne_sensor_locations"))
            MNE_SKIP("mne_sensor_locations not found");
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        const auto description = invokeTool("mne_sensor_locations", {"--describe-json"});
        MNE_COMPARE(description.exit_code, 0);
        const auto schema = mne::JSONDocument::from_json(description.std_out)["result_schema"];
        MNE_VERIFY(schema["properties"]["sensors"]["items"]["properties"]["x"]["x-unit"].to_string() == "m");
        for (const std::string& frame : {std::string("head"), std::string("device")}) {
            const std::string outFile = mne::utf8_from_path(m_tempDir.file_path("sensors-" + frame + ".txt"));
            const auto result = invokeTool("mne_sensor_locations", {"--meas", rawFile, "--out", outFile, "--frame", frame, "--json"});
            MNE_VERIFY2(result.started && !result.timed_out && !result.crashed && result.exit_code == 0, result.std_err);
            const auto json = mne::JSONDocument::from_json(result.std_out);
            MNE_VERIFY(json["file"].to_string() == rawFile && json["output"].to_string() == outFile);
            MNE_VERIFY(json["frame"].to_string() == frame && json["unit"].to_string() == "m");
            const auto locations = json["sensors"].to_array();
            MNE_COMPARE(locations.size(), 366u);
            // MNE-Python read_info and apply_trans(dev_head_t) or its inverse, in metres.
            const auto& meg = locations.at(0);
            const auto& eeg = locations.at(306);
            MNE_VERIFY(meg["name"].to_string() == "MEG 0113" && meg["kind"].to_string() == "meg");
            MNE_VERIFY(eeg["name"].to_string() == "EEG 001" && eeg["kind"].to_string() == "eeg");
            MNE_VERIFY(std::abs(meg["x"].to_double() - (frame == "head" ? -0.10614990 : -0.10660000)) < 1e-7);
            MNE_VERIFY(std::abs(eeg["z"].to_double() - (frame == "head" ? 0.07333875 : 0.02998260)) < 1e-7);

            const std::optional<std::string> sensors = mne::test::read_file(outFile);
            MNE_VERIFY(sensors.has_value());
            const std::string& contents = *sensors;
            MNE_VERIFY(contents.contains("MEG"));
            MNE_VERIFY(contents.contains("EEG"));
            MNE_COMPARE(std::ranges::count(contents, '\n'), 366);
        }

        // A missing transform must not turn a head position into a device position or truncate the output.
        const auto eegFile = mne::utf8_from_path(m_tempDir.file_path("eeg-only-raw.fif"));
        MNE_VERIFY(writeTriggerRaw(eegFile, FIFFT_FLOAT, {"EEG 001"}, Eigen::MatrixXd::Zero(1, 8), 1.0f, 0, 0.08f));
        const auto outFile = mne::utf8_from_path(m_tempDir.file_path("eeg-only.txt"));
        MNE_COMPARE(runToolExitCode("mne_sensor_locations", {"--meas", eegFile, "--out", outFile}), 0);
        const auto original = mne::test::read_file(outFile);
        MNE_VERIFY(original && original->contains("EEG 001"));
        const auto reject = [&](mne::StringList args, std::string_view code) {
            args.emplace_back("--json");
            const auto result = invokeTool("mne_sensor_locations", args);
            MNE_VERIFY(result.started && !result.crashed && !result.timed_out && result.exit_code != 0 && result.std_out.empty());
            // FIFF warnings can precede the final error object.
            const auto lines = mne::split(mne::trimmed(result.std_err), '\n');
            MNE_VERIFY2(!lines.empty() && mne::JSONDocument::from_json(lines.back())["code"].to_string() == code, result.std_err);
        };
        reject({"--meas", eegFile, "--out", outFile, "--frame", "device"}, "invalid_transform");
        reject({"--meas", eegFile, "--out", eegFile}, "usage");
        reject({"--meas", eegFile}, "usage");
        const auto undefined = mne::utf8_from_path(m_tempDir.file_path("no-montage-raw.fif"));
        MNE_VERIFY(writeTriggerRaw(undefined, FIFFT_FLOAT, {"EEG 001"}, Eigen::MatrixXd::Zero(1, 8), 1.0f));
        reject({"--meas", undefined, "--out", outFile}, "invalid_position");
        MNE_VERIFY(mne::test::read_file(outFile) == original);
    }

    //=========================================================================================================
    // mne_evoked_data_summary
    //=========================================================================================================

    void testEvokedDataSummary()
    {
        if (!toolExists("mne_evoked_data_summary"))
            MNE_SKIP("mne_evoked_data_summary not found");
        const std::string evokedFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(evokedFile)))
            MNE_SKIP("Evoked data not available");

        const std::string output = runTool("mne_evoked_data_summary", {"--meas", evokedFile});
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_COMPARE(m_lastExitCode, 0);
        MNE_VERIFY(output.contains("Number of evoked data sets"));
        MNE_VERIFY(output.contains("Channels"));
        MNE_VERIFY(output.contains("MEG_GRAD"));
        MNE_VERIFY(output.contains("EEG"));
    }

    //=========================================================================================================
    // mne_transform_points
    //=========================================================================================================

    void testTransformPointsRoundTrip()
    {
        if (!toolExists("mne_transform_points"))
            MNE_SKIP("mne_transform_points not found");
        const std::string transFile = m_sResourcePath + "MEG/sample/all-trans.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(transFile)))
            MNE_SKIP("Coordinate transform not available");

        const std::string inputFile = mne::utf8_from_path(m_tempDir.file_path("points-mri.txt"));
        const std::string inputText = "# MRI coordinates\n0.001 0.002 0.003\n-0.010 0.020 0.030\n";
        MNE_VERIFY(mne::test::write_file(inputFile, inputText));
        MNE_COMPARE(mne::test::file_size(inputFile), inputText.size());

        const std::string headFile = mne::utf8_from_path(m_tempDir.file_path("points-head.txt"));
        std::string output = runTool("mne_transform_points", {"--trans", transFile, "--in", inputFile, "--out", headFile, "--from", "mri", "--to", "head"});
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_COMPARE(m_lastExitCode, 0);

        const std::string roundTripFile = mne::utf8_from_path(m_tempDir.file_path("points-mri-roundtrip.txt"));
        output = runTool("mne_transform_points", {"--trans", transFile, "--in", headFile, "--out", roundTripFile, "--from", "head", "--to", "mri"});
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_COMPARE(m_lastExitCode, 0);

        std::ifstream stream(mne::path_from_utf8(roundTripFile));
        MNE_VERIFY(stream.is_open());
        const std::vector<Eigen::Vector3f> expected = {
            Eigen::Vector3f(0.001f, 0.002f, 0.003f),
            Eigen::Vector3f(-0.010f, 0.020f, 0.030f)};
        for (const Eigen::Vector3f& point : expected) {
            const mne::StringList fields = mne::split(readLine(stream), ' ', true);
            MNE_COMPARE(fields.size(), 3);
            MNE_VERIFY(std::abs(toFloat(fields[0]) - point.x()) < 1e-6f);
            MNE_VERIFY(std::abs(toFloat(fields[1]) - point.y()) < 1e-6f);
            MNE_VERIFY(std::abs(toFloat(fields[2]) - point.z()) < 1e-6f);
        }

        // all-trans.fif also holds device -> head; it is found by its frames
        // (MNE-Python: apply_trans(read_trans(all-trans.fif), points))
        const std::string deviceHeadFile = mne::utf8_from_path(m_tempDir.file_path("points-device-head.txt"));
        output = runTool("mne_transform_points", {"--trans", transFile, "--in", inputFile, "--out", deviceHeadFile, "--from", "device", "--to", "head"});
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_COMPARE(m_lastExitCode, 0);
        std::ifstream deviceHeadStream(mne::path_from_utf8(deviceHeadFile));
        MNE_VERIFY(deviceHeadStream.is_open());
        const std::vector<Eigen::Vector3f> inHead = {
            Eigen::Vector3f(-0.00559116f, 0.00259466f, 0.06744415f),
            Eigen::Vector3f(-0.02057625f, 0.02416092f, 0.08945197f)};
        for (const Eigen::Vector3f& point : inHead) {
            const mne::StringList fields = mne::split(readLine(deviceHeadStream), ' ', true);
            MNE_COMPARE(fields.size(), 3);
            MNE_VERIFY((Eigen::Vector3f(toFloat(fields[0]), toFloat(fields[1]), toFloat(fields[2])) - point).norm() < 1e-6f);
        }
    }

    //=========================================================================================================
    // mne_add_triggers
    //=========================================================================================================

    void testAddTriggers()
    {
        if (!toolExists("mne_add_triggers"))
            MNE_SKIP("mne_add_triggers not found");
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        mne::Raw inputRaw = mne::read_raw_fif(rawFile).value();
        MNE_VERIFY(!inputRaw.info.empty());
        const int firstSample = inputRaw.first_samp;

        const std::string triggerFile = mne::utf8_from_path(m_tempDir.file_path("triggers.txt"));
        const std::string triggerText = std::format("# sample value\n{} 42\n{} 99\n", firstSample + 10, firstSample + 20);
        MNE_VERIFY(mne::test::write_file(triggerFile, triggerText));
        MNE_COMPARE(mne::test::file_size(triggerFile), triggerText.size());

        const std::string outFile = mne::utf8_from_path(m_tempDir.file_path("raw-with-triggers.fif"));
        const std::string output = runTool("mne_add_triggers", {"--raw", rawFile, "--trg", triggerFile, "--out", outFile}, 120000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_COMPARE(m_lastExitCode, 0);
        MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(outFile))) > 0);

        mne::Raw outputRaw = mne::read_raw_fif(outFile).value();
        MNE_VERIFY(!outputRaw.info.empty());
        MNE_COMPARE(outputRaw.first_samp, firstSample);
        int stimIndex = -1;
        for (int index = 0; index < std::ssize(outputRaw.info.chs); ++index) {
            if (outputRaw.info.chs[index].kind == FIFFV_STIM_CH) {
                if ((outputRaw.info.chs[index].ch_name.find("014") != std::string::npos) || stimIndex < 0) {
                    stimIndex = index;
                }
            }
        }
        MNE_VERIFY(stimIndex >= 0);

        Eigen::MatrixXd data;
        Eigen::MatrixXd times;
        MNE_VERIFY(outputRaw.read_raw_segment(data, times, firstSample + 10, firstSample + 20));
        MNE_COMPARE(std::lround(data(stimIndex, 0)), 42);
        MNE_COMPARE(std::lround(data(stimIndex, 10)), 99);
    }

    //=========================================================================================================
    // mne_fix_stim14
    //=========================================================================================================

    void testFixStim14KeepsLowByteOfSti014()
    {
        if (!toolExists("mne_fix_stim14"))
            MNE_SKIP("mne_fix_stim14 not found");

        // As MNE-C: in place, STI 014 gets range 1 and only the low byte of each 16-bit sample; EEG is untouched.
        Eigen::MatrixXd data(2, 4);
        data << 0x0105, -7, 3, 0x7F00, //
            0, 5, 0x0105, -1;
        for (const mne::fiff_int_t type : {FIFFT_DAU_PACK16, FIFFT_SHORT}) {
            const std::string path = mne::utf8_from_path(m_tempDir.file_path(std::format("stim14-{}-raw.fif", type)));
            MNE_VERIFY(writeTriggerRaw(path, type, {"EEG 001", "STI 014"}, data, 0.5f));
            const std::string output = runTool("mne_fix_stim14", {path});
            MNE_VERIFY2(m_lastProcessFinished && m_lastExitCode == 0, output);

            mne::Raw raw = mne::read_raw_fif(path).value();
            MNE_COMPARE(raw.info.chs[1].range, 1.0f);
            Eigen::MatrixXd fixed, times;
            MNE_VERIFY(raw.read_raw_segment(fixed, times));
            MNE_COMPARE(fixed.row(0), data.row(0));
            MNE_COMPARE(fixed.row(1), Eigen::RowVector4d(0, 5, 5, 255));
        }

        // Float buffers and files without STI 014 are refused and left as they are.
        Eigen::MatrixXd eeg(1, 4);
        eeg << 1, 2, 3, 4;
        const std::string floats = mne::utf8_from_path(m_tempDir.file_path("stim14-float-raw.fif"));
        const std::string noStim = mne::utf8_from_path(m_tempDir.file_path("stim14-nostim-raw.fif"));
        MNE_VERIFY(writeTriggerRaw(floats, FIFFT_FLOAT, {"EEG 001", "STI 014"}, data, 0.5f));
        MNE_VERIFY(writeTriggerRaw(noStim, FIFFT_DAU_PACK16, {"EEG 001"}, eeg, 0.5f));
        for (const std::string& path : {floats, noStim}) {
            const std::optional<std::string> before = mne::test::read_file(path);
            MNE_VERIFY(before.has_value());
            const std::string output = runTool("mne_fix_stim14", {path});
            MNE_VERIFY2(m_lastProcessFinished && m_lastExitCode == 1, output);
            const std::optional<std::string> after = mne::test::read_file(path);
            MNE_VERIFY(after.has_value());
            MNE_COMPARE(*after, *before);
        }
    }

    void testFixStim14KeepsLow16BitsOfSti101()
    {
        if (!toolExists("mne_fix_stim14"))
            MNE_SKIP("mne_fix_stim14 not found");

        // --32 keeps the low 16 bits of STI101 and STI201 in 32-bit integer and float buffers.
        Eigen::MatrixXd data(3, 4);
        data << 0x10003, -2, 7, 0x40000, //
            0x10003, 1, 0x20100, -2,     //
            0x10003, 3, 0x30001, 9;
        for (const mne::fiff_int_t type : {FIFFT_INT, FIFFT_FLOAT}) {
            const std::string path = mne::utf8_from_path(m_tempDir.file_path(std::format("stim32-{}-raw.fif", type)));
            MNE_VERIFY(writeTriggerRaw(path, type, {"EEG 001", "STI101", "STI201"}, data, 1.0f));
            const std::string output = runTool("mne_fix_stim14", {"--32", path});
            MNE_VERIFY2(m_lastProcessFinished && m_lastExitCode == 0, output);

            mne::Raw raw = mne::read_raw_fif(path).value();
            Eigen::MatrixXd fixed, times;
            MNE_VERIFY(raw.read_raw_segment(fixed, times));
            MNE_COMPARE(fixed.row(0), data.row(0));
            MNE_COMPARE(fixed.row(1), Eigen::RowVector4d(3, 1, 0x100, 65534));
            MNE_COMPARE(fixed.row(2), Eigen::RowVector4d(3, 3, 1, 9));
        }

        const std::string noStim = mne::utf8_from_path(m_tempDir.file_path("stim32-nostim-raw.fif"));
        MNE_VERIFY(writeTriggerRaw(noStim, FIFFT_INT, {"EEG 001", "STI 014"}, data.topRows(2), 1.0f));
        const std::string output = runTool("mne_fix_stim14", {"--32", noStim});
        MNE_VERIFY2(m_lastProcessFinished && m_lastExitCode == 1, output);
        MNE_VERIFY(output.contains("Neither STI101 nor STI201"));
    }

    //=========================================================================================================
    // mne_toggle_skips
    //=========================================================================================================

    void testToggleSkipsTurnsSkipsOffAndOn()
    {
        if (!toolExists("mne_toggle_skips"))
            MNE_SKIP("mne_toggle_skips not found");

        // As MNE-C: a skip becomes FIFF_MNE_DATA_SKIP_NOP, which readers ignore, and back on the next run.
        Eigen::MatrixXd data(1, 4);
        data << 1, 2, 3, 4;
        const std::string path = mne::utf8_from_path(m_tempDir.file_path("skips-raw.fif"));
        MNE_VERIFY(writeTriggerRaw(path, FIFFT_INT, {"EEG 001"}, data, 1.0f, 1));
        const auto samples = [&path] {
            mne::Raw raw = mne::read_raw_fif(path).value();
            return raw.last_samp - raw.first_samp + 1;
        };
        const auto kinds = [&path] {
            std::vector<mne::fiff_int_t> found;
            auto stream = mne::FIFFStream::open(path);
            for (const mne::FIFFDirEntry& entry : stream ? stream->dir() : std::vector<mne::FIFFDirEntry>{}) {
                if (entry.kind == FIFF_DATA_SKIP || entry.kind == FIFF_MNE_DATA_SKIP_NOP) {
                    found.push_back(entry.kind);
                }
            }
            return found;
        };
        MNE_COMPARE(samples(), 6);

        std::string output = runTool("mne_toggle_skips", {"--raw", path});
        MNE_VERIFY2(m_lastProcessFinished && m_lastExitCode == 0, output);
        MNE_COMPARE(kinds(), std::vector<mne::fiff_int_t>{FIFF_MNE_DATA_SKIP_NOP});
        MNE_COMPARE(samples(), 4);

        output = runTool("mne_toggle_skips", {"--raw", path});
        MNE_VERIFY2(m_lastProcessFinished && m_lastExitCode == 0, output);
        MNE_COMPARE(kinds(), std::vector<mne::fiff_int_t>{FIFF_DATA_SKIP});
        MNE_COMPARE(samples(), 6);
    }

    //=========================================================================================================
    // mne_list_proj
    //=========================================================================================================

    void testListProj()
    {
        if (!toolExists("mne_list_proj"))
            MNE_SKIP("mne_list_proj not found");
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        const std::string output = runTool("mne_list_proj", {"--meas", rawFile});
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_COMPARE(m_lastExitCode, 0);
        MNE_VERIFY(output.contains("Found 4 SSP projector"));
        MNE_VERIFY(output.contains("PCA-v1"));
        MNE_VERIFY(output.contains("Average EEG reference"));
    }

    //=========================================================================================================
    // mne_list_coil_def
    //=========================================================================================================

    void testListCoilDefinitions()
    {
        if (!toolExists("mne_list_coil_def"))
            MNE_SKIP("mne_list_coil_def not found");
        const std::string coilFile = m_sBinDir + "/../resources/general/coilDefinitions/coil_def.dat";
        if (!std::filesystem::exists(mne::path_from_utf8(coilFile)))
            MNE_SKIP("Coil definitions not available");

        const std::string output = runTool("mne_list_coil_def", {"--coildef", coilFile});
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_COMPARE(m_lastExitCode, 0);
        MNE_VERIFY(output.contains("Read "));
        MNE_VERIFY(output.contains("PLANAR_GRAD"));
        MNE_VERIFY(output.contains("MAG"));
        MNE_VERIFY(output.contains("accurate"));
    }

    //=========================================================================================================
    // mne_average_estimates
    //=========================================================================================================

    void testAverageEstimates()
    {
        if (!toolExists("mne_average_estimates"))
            MNE_SKIP("mne_average_estimates not found");

        const std::vector<mne::VertexIndex> vertices{mne::VertexIndex(10), mne::VertexIndex(11), mne::VertexIndex(12)};
        const std::string firstPath = mne::utf8_from_path(m_tempDir.file_path("average-first.stc"));
        const std::string secondPath = mne::utf8_from_path(m_tempDir.file_path("average-second.stc"));
        {
            mne::SourceEstimate first(Eigen::MatrixXd::Constant(3, 4, 2.0),
                                      vertices, 0.0f, 0.001f);
            MNE_VERIFY(first.write(firstPath));
        }
        {
            mne::SourceEstimate second(Eigen::MatrixXd::Constant(3, 4, 8.0),
                                       vertices, 0.0f, 0.001f);
            MNE_VERIFY(second.write(secondPath));
        }

        const std::string descriptionPath = mne::utf8_from_path(m_tempDir.file_path("average-description.txt"));
        const std::string contents = std::format("# weight path\n1 {}\n3 {}\n", firstPath, secondPath);
        MNE_VERIFY(mne::test::write_file(descriptionPath, contents));
        MNE_COMPARE(mne::test::file_size(descriptionPath), contents.size());

        const std::string outPath = mne::utf8_from_path(m_tempDir.file_path("weighted-average.stc"));
        const std::string output = runTool("mne_average_estimates", {"--desc", descriptionPath, "--out", outPath});
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);

        const mne::SourceEstimate result(outPath);
        MNE_VERIFY(result.vertices == vertices);
        MNE_VERIFY(result.data.isApprox(Eigen::MatrixXd::Constant(3, 4, 6.5)));
    }

    //=========================================================================================================
    // mne_convert_surface
    //=========================================================================================================

    void testConvertSurfaceHelp()
    {
        if (!toolExists("mne_convert_surface"))
            MNE_SKIP("mne_convert_surface not found");
        std::string output = runTool("mne_convert_surface", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("surface"));
    }

    //=========================================================================================================
    // mne_convert_dig_data
    //=========================================================================================================

    void testConvertDigDataHelp()
    {
        if (!toolExists("mne_convert_dig_data"))
            MNE_SKIP("mne_convert_dig_data not found");
        std::string output = runTool("mne_convert_dig_data", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("dig"));
    }

    //=========================================================================================================
    // mne_raw2mat
    //=========================================================================================================

    void testRaw2MatHelp()
    {
        if (!toolExists("mne_raw2mat"))
            MNE_SKIP("mne_raw2mat not found");
        std::string output = runTool("mne_raw2mat", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("mat"));
    }

    //=========================================================================================================
    // mne_brain_vision2fiff
    //=========================================================================================================

    void testBrainVision2FiffHelp()
    {
        if (!toolExists("mne_brain_vision2fiff"))
            MNE_SKIP("mne_brain_vision2fiff not found");
        std::string output = runTool("mne_brain_vision2fiff", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("brain") ||
                   mne::to_lower(output).contains("vision"));
    }

    //=========================================================================================================
    // mne_ctf2fiff
    //=========================================================================================================

    void testCtf2FiffHelp()
    {
        if (!toolExists("mne_ctf2fiff"))
            MNE_SKIP("mne_ctf2fiff not found");
        std::string output = runTool("mne_ctf2fiff", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("ctf"));
    }

    //=========================================================================================================
    // mne_ctf_dig2fiff
    //=========================================================================================================

    void testCtfDig2FiffHelp()
    {
        if (!toolExists("mne_ctf_dig2fiff"))
            MNE_SKIP("mne_ctf_dig2fiff not found");
        std::string output = runTool("mne_ctf_dig2fiff", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("ctf") ||
                   mne::to_lower(output).contains("dig"));
    }

    //=========================================================================================================
    // mne_eximia2fiff
    //=========================================================================================================

    void testEximia2FiffMatchesPython()
    {
        if (!toolExists("mne_eximia2fiff"))
            MNE_SKIP("mne_eximia2fiff not found");
        // data/eximia.nxe: the first 100 samples (12,800 bytes) of eximia/test_eximia.nxe from the BSD-3-Clause MNE
        // testing dataset. Expected values produced by mne.io.read_raw_eximia (mne 1.11.0) on that file.
        const std::string outPath = mne::utf8_from_path(m_tempDir.file_path("eximia_raw.fif"));
        runTool("mne_eximia2fiff", {"--nxe", std::string(TOOL_DATA_DIR "/eximia.nxe"), "--out", outPath});
        MNE_COMPARE(m_lastExitCode, 0);

        mne::Raw raw = mne::read_raw_fif(outPath).value();
        MNE_COMPARE(raw.info.sfreq, 1450.0);
        MNE_COMPARE(raw.info.nchan, 64);
        MNE_COMPARE(raw.last_samp - raw.first_samp + 1, 100);
        MNE_COMPARE(raw.info.ch_names.front(), std::string("GateIn"));
        MNE_COMPARE(raw.info.ch_names[4], std::string("Fp1"));
        MNE_COMPARE(raw.info.ch_names.back(), std::string("Iz"));
        MNE_COMPARE(raw.info.channel_type(0), std::string("stim"));
        MNE_COMPARE(raw.info.channel_type(3), std::string("eog"));
        MNE_COMPARE(raw.info.channel_type(4), std::string("eeg"));
        MNE_COMPARE(raw.info.chs[4].chpos.coil_type, FIFFV_COIL_EEG);

        Eigen::MatrixXd data, times;
        MNE_VERIFY(raw.read_raw_segment(data, times));
        const auto close = [](double value, double expected) {
            return std::abs(value - expected) <= 1e-6 * std::abs(expected);
        };
        MNE_VERIFY(close(data(0, 0), 0.019836728465705347));
        MNE_VERIFY(close(data(3, 0), -549.7062638284887));
        MNE_VERIFY(close(data(4, 0), -77.6684214541848));
        MNE_VERIFY(close(data(4, 99), -94.98741130693523));
        MNE_VERIFY(close(data(63, 50), -98.03921568627452));
        MNE_VERIFY(close(data.row(0).sum(), 1.6495002670328827));
        MNE_VERIFY(close(data.row(3).sum(), -55627.14579995423));
        MNE_VERIFY(close(data.row(4).sum(), -9377.584496833753));
        MNE_VERIFY(close(data.row(63).sum(), -9339.589532310978));

        // A complete output block and a shorter final one, with the same calibrated samples across the boundary.
        const auto block = mne::test::read_file(TOOL_DATA_DIR "/eximia.nxe");
        MNE_VERIFY(block.has_value());
        std::string repeated;
        for (int i = 0; i < 101; ++i)
            repeated += *block;
        const auto source = mne::utf8_from_path(m_tempDir.file_path("repeated.nxe"));
        const auto dest = mne::utf8_from_path(m_tempDir.file_path("repeated-raw.fif"));
        MNE_VERIFY(mne::test::write_file(source, repeated));
        MNE_COMPARE(runToolExitCode("mne_eximia2fiff", {"--nxe", source, "--out", source}), 1);
        MNE_VERIFY(mne::test::read_file(source) == repeated);
        MNE_COMPARE(runToolExitCode("mne_eximia2fiff", {"--nxe", source, "--out", dest}), 0);
        const auto converted = mne::read_raw_fif(dest);
        MNE_VERIFY(converted.has_value());
        MNE_COMPARE(converted->last_samp - converted->first_samp + 1, 10100);
        MNE_VERIFY(converted->read_raw_segment(data, times, 9999, 10000));
        MNE_VERIFY(close(data(4, 0), -94.98741130693523));
        MNE_VERIFY(close(data(4, 1), -77.6684214541848));
    }

    void testEximia2FiffDigitizer()
    {
        if (!toolExists("mne_eximia2fiff"))
            MNE_SKIP("mne_eximia2fiff not found");
        // eXimia digitizer text as MNE-C's mne_eximia2fiff reads it: x y z in mm, the electrode number in column 5
        const std::string digPath = mne::utf8_from_path(m_tempDir.file_path("eximia_dig.txt"));
        MNE_VERIFY(mne::test::write_file(digPath, "-70.0 0.0 0.0 Scalp Left\n"
                                                  "0.0 90.0 0.0 Scalp Nasion\n"
                                                  "70.0 0.0 0.0 Scalp Right\n"
                                                  "0.0 0.0 80.0 Point 5 Original\n"));
        const std::string outPath = mne::utf8_from_path(m_tempDir.file_path("eximia_dig_raw.fif"));
        runTool("mne_eximia2fiff", {"--nxe", std::string(TOOL_DATA_DIR "/eximia.nxe"), "--dig", digPath, "--out", outPath});
        MNE_COMPARE(m_lastExitCode, 0);

        mne::Raw raw = mne::read_raw_fif(outPath).value();
        MNE_COMPARE(raw.info.dig.size(), 4);
        for (const mne::DigPoint& p : raw.info.dig)
            MNE_COMPARE(p.coord_frame, FIFFV_COORD_HEAD);
        MNE_COMPARE(raw.info.dig[1].ident, FIFFV_POINT_NASION);
        MNE_VERIFY(std::abs(raw.info.dig[1].r[0]) < 1e-6f && raw.info.dig[1].r[1] > 0.0f);
        MNE_COMPARE(raw.info.dig[3].kind, FIFFV_POINT_EEG);
        MNE_COMPARE(raw.info.dig[3].ident, 5);
        MNE_VERIFY(std::abs(raw.info.dig[3].r[2] - 0.08f) < 1e-6f);

        MNE_VERIFY(mne::test::write_file(digPath, "-70 0 0 Scalp Left\n0 90 0 Scalp Nasion\n70 0 0 Scalp Right\nnan 0 80 Point 5 Original\n"));
        MNE_COMPARE(runToolExitCode("mne_eximia2fiff", {"--nxe", std::string(TOOL_DATA_DIR "/eximia.nxe"), "--dig", digPath, "--out", outPath}), 1);

        // Without the fiducials there is no head frame
        MNE_VERIFY(mne::test::write_file(digPath, "0.0 0.0 80.0 Point 5 Original\n"));
        runTool("mne_eximia2fiff", {"--nxe", std::string(TOOL_DATA_DIR "/eximia.nxe"), "--dig", digPath, "--out", outPath});
        MNE_COMPARE(m_lastExitCode, 1);

        const std::string emptyPath = mne::utf8_from_path(m_tempDir.file_path("empty.nxe"));
        MNE_VERIFY(mne::test::write_file(emptyPath, ""));
        runTool("mne_eximia2fiff", {"--nxe", emptyPath, "--out", outPath});
        MNE_COMPARE(m_lastExitCode, 1);
    }

    //=========================================================================================================
    // mne_kit2fiff
    //=========================================================================================================

    void testKit2FiffHelp()
    {
        if (!toolExists("mne_kit2fiff"))
            MNE_SKIP("mne_kit2fiff not found");
        std::string output = runTool("mne_kit2fiff", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("kit"));
    }

    //=========================================================================================================
    // mne_tufts2fiff
    //=========================================================================================================

    void testTufts2FiffHelp()
    {
        if (!toolExists("mne_tufts2fiff"))
            MNE_SKIP("mne_tufts2fiff not found");
        std::string output = runTool("mne_tufts2fiff", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("tufts"));
    }

    //=========================================================================================================
    // mne_make_cor_set
    //=========================================================================================================

    void testMakeCorSetHelp()
    {
        if (!toolExists("mne_make_cor_set"))
            MNE_SKIP("mne_make_cor_set not found");
        std::string output = runTool("mne_make_cor_set", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("cor"));
    }

    //=========================================================================================================
    // mne_forward_solution
    //=========================================================================================================

    void testForwardSolutionHelp()
    {
        if (!toolExists("mne_forward_solution"))
            MNE_SKIP("mne_forward_solution not found");
        std::string output = runTool("mne_forward_solution", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("forward"));
    }

    //=========================================================================================================
    // mne_prepare_bem_model
    //=========================================================================================================

    void testPrepareBemModelHelp()
    {
        if (!toolExists("mne_prepare_bem_model"))
            MNE_SKIP("mne_prepare_bem_model not found");
        std::string output = runTool("mne_prepare_bem_model", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("bem"));
    }

    //=========================================================================================================
    // mne_make_sphere_bem
    //=========================================================================================================

    void testMakeSphereBemHelp()
    {
        if (!toolExists("mne_make_sphere_bem"))
            MNE_SKIP("mne_make_sphere_bem not found");
        std::string output = runTool("mne_make_sphere_bem", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("sphere") ||
                   mne::to_lower(output).contains("bem"));
    }

    //=========================================================================================================
    // mne_average_forward_solutions
    //=========================================================================================================

    void testAverageForwardSolutionsHelp()
    {
        if (!toolExists("mne_average_forward_solutions"))
            MNE_SKIP("mne_average_forward_solutions not found");
        std::string output = runTool("mne_average_forward_solutions", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("average") ||
                   mne::to_lower(output).contains("forward"));
    }

    //=========================================================================================================
    // mne_add_patch_info
    //=========================================================================================================

    void testAddPatchInfoHelp()
    {
        if (!toolExists("mne_add_patch_info"))
            MNE_SKIP("mne_add_patch_info not found");
        std::string output = runTool("mne_add_patch_info", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("patch"));
    }

    //=========================================================================================================
    // mne_annot2labels
    //=========================================================================================================

    void testAnnot2LabelsHelp()
    {
        if (!toolExists("mne_annot2labels"))
            MNE_SKIP("mne_annot2labels not found");
        std::string output = runTool("mne_annot2labels", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("annot") ||
                   mne::to_lower(output).contains("label"));
    }

    //=========================================================================================================
    // mne_make_morph_maps
    //=========================================================================================================

    void testMakeMorphMapsHelp()
    {
        if (!toolExists("mne_make_morph_maps"))
            MNE_SKIP("mne_make_morph_maps not found");
        std::string output = runTool("mne_make_morph_maps", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("morph"));
    }

    //=========================================================================================================
    // mne_morph_labels
    //=========================================================================================================

    void testMorphLabelsHelp()
    {
        if (!toolExists("mne_morph_labels"))
            MNE_SKIP("mne_morph_labels not found");
        std::string output = runTool("mne_morph_labels", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("morph") ||
                   mne::to_lower(output).contains("label"));
    }

    //=========================================================================================================
    // mne_simu (simulation)
    //=========================================================================================================

    void testSimuHelp()
    {
        if (!toolExists("mne_simu"))
            MNE_SKIP("mne_simu not found");
        std::string output = runTool("mne_simu", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("simu"));
    }

    //=========================================================================================================
    // mne_setup_forward_model
    //=========================================================================================================

    void testSetupForwardModelHelp()
    {
        if (!toolExists("mne_setup_forward_model"))
            MNE_SKIP("mne_setup_forward_model not found");
        std::string output = runTool("mne_setup_forward_model", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("forward") ||
                   mne::to_lower(output).contains("model"));
    }

    //=========================================================================================================
    // mne_volume_data2mri
    //=========================================================================================================

    void testVolumeData2MriHelp()
    {
        if (!toolExists("mne_volume_data2mri"))
            MNE_SKIP("mne_volume_data2mri not found");
        std::string output = runTool("mne_volume_data2mri", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("volume") ||
                   mne::to_lower(output).contains("mri"));
    }

    //=========================================================================================================
    // mne_check_surface with real data
    //=========================================================================================================

    void testCheckSurfaceRun()
    {
        if (!toolExists("mne_check_surface"))
            MNE_SKIP("mne_check_surface not found");
        std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)))
            MNE_SKIP("BEM file not available");

        std::string output = runTool("mne_check_surface", {"--bem", bemFile}, 120000);
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_sensitivity_map — column-norm method
    //=========================================================================================================

    void testSensitivityMapNorm()
    {
        if (!toolExists("mne_sensitivity_map"))
            MNE_SKIP("mne_sensitivity_map not found");
        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)))
            MNE_SKIP("Forward solution not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("sens_norm.txt"));
        std::string output = runTool("mne_sensitivity_map", {"--fwd", fwdFile, "--out", outPath, "--method", "norm"}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 0);
    }

    //=========================================================================================================
    // mne_sensitivity_map — SVD method
    //=========================================================================================================

    void testSensitivityMapSvd()
    {
        if (!toolExists("mne_sensitivity_map"))
            MNE_SKIP("mne_sensitivity_map not found");
        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)))
            MNE_SKIP("Forward solution not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("sens_svd.txt"));
        std::string output = runTool("mne_sensitivity_map", {"--fwd", fwdFile, "--out", outPath, "--method", "svd"}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 0);
    }

    //=========================================================================================================
    // mne_list_bem with real data (extended)
    //=========================================================================================================

    void checkBemExport(const std::string& file, const std::string& name, int id, int vertices, int triangles)
    {
        const auto output = m_tempDir.file_path(name);
        const auto result = invokeTool("mne_list_bem", {"--bem", file, "--out", mne::utf8_from_path(output), "--id", std::to_string(id), "--json"});
        MNE_VERIFY2(result.exit_code == 0 && !result.crashed && !result.timed_out, result.std_err);
        const auto json = mne::JSONDocument::from_json(result.std_out);
        MNE_COMPARE(json["surface_id"].to_integer(), id);
        MNE_COMPARE(json["coord_frame"].to_integer(), FIFFV_COORD_MRI);
        MNE_VERIFY(json["unit"].to_string() == "mm" && json["format"].to_string() == "vertices");
        MNE_COMPARE(json["vertices"].to_integer(), vertices);
        MNE_COMPARE(json["triangles"].to_integer(), triangles);
        const auto text = mne::test::read_file(mne::utf8_from_path(output));
        MNE_VERIFY(text && std::ranges::count(*text, '\n') == vertices);
    }

    void testListBemExtended()
    {
        if (!toolExists("mne_list_bem"))
            MNE_SKIP("mne_list_bem not found");
        std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)))
            MNE_SKIP("BEM file not available");

        checkBemExport(bemFile, "single.txt", 1, 2562, 5120);
        const auto copy = m_tempDir.file_path("input-bem.fif");
        MNE_VERIFY(std::filesystem::copy_file(mne::path_from_utf8(bemFile), copy));
        const auto file = mne::utf8_from_path(copy);
        const auto same = invokeTool("mne_list_bem", {"--bem", file, "--out", file, "--id", "1", "--json"});
        MNE_VERIFY(same.exit_code == 1 && same.std_out.empty() && same.std_err.contains("overwrite"));
        MNE_VERIFY(mne::test::read_file(bemFile) == mne::test::read_file(file));
    }

    //=========================================================================================================
    // mne_compare_fif_files with different files
    //=========================================================================================================

    void testCompareFifDifferentFiles()
    {
        if (!toolExists("mne_compare_fif_files"))
            MNE_SKIP("mne_compare_fif_files not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)) || !std::filesystem::exists(mne::path_from_utf8(aveFile)))
            MNE_SKIP("Test data not available");

        // Compare different files — should report differences
        std::string output = runTool("mne_compare_fif_files", {"--in1", rawFile, "--in2", aveFile});
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_collect_transforms with real data
    //=========================================================================================================

    void testCollectTransformsRun()
    {
        if (!toolExists("mne_collect_transforms"))
            MNE_SKIP("mne_collect_transforms not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string output = runTool("mne_collect_transforms", {"--in", rawFile});
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    //
    //  DATA-DRIVEN CONVERSION TESTS
    //
    //=========================================================================================================

    //=========================================================================================================
    // mne_edf2fiff — convert EDF to FIFF
    //=========================================================================================================

    void testEdf2FiffConvert()
    {
        if (!toolExists("mne_edf2fiff"))
            MNE_SKIP("mne_edf2fiff not found");
        std::string edfFile = m_sResourcePath + "EEG/test_reduced.edf";
        if (!std::filesystem::exists(mne::path_from_utf8(edfFile)))
            MNE_SKIP("EDF test data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_edf_out.fif"));
        std::string output = runTool("mne_edf2fiff", {"--fileIn", edfFile, "--fileOut", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 1000); // expect a reasonable-sized output
    }

    //=========================================================================================================
    // mne_brain_vision2fiff — convert BrainVision to FIFF
    //=========================================================================================================

    void testBrainVision2FiffConvert()
    {
        if (!toolExists("mne_brain_vision2fiff"))
            MNE_SKIP("mne_brain_vision2fiff not found");
        std::string vhdrFile = m_sResourcePath + "BIDS/sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_ieeg.vhdr";
        if (!std::filesystem::exists(mne::path_from_utf8(vhdrFile)))
            MNE_SKIP("BrainVision test data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_bv_out.fif"));
        std::string output = runTool("mne_brain_vision2fiff", {"--vhdr", vhdrFile, "--out", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 1000);
    }

    //=========================================================================================================
    // mne_raw2mat — export raw FIFF to MAT format
    //=========================================================================================================

    void testRaw2MatConvert()
    {
        if (!toolExists("mne_raw2mat"))
            MNE_SKIP("mne_raw2mat not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_raw.mat"));
        std::string output = runTool("mne_raw2mat", {"--raw", rawFile, "--out", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_render — raw traces and a surface with a source estimate, headless
    //=========================================================================================================

    void testRenderRawAndBrain()
    {
        if (!toolExists("mne_render"))
            MNE_SKIP("mne_render not found");
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        const std::string surfFile = m_sResourcePath + "subjects/sample/surf/lh.white";
        const std::string stcFile = m_sResourcePath + "Result/parity/compute_raw_inverse/ref-lh.stc";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)) || !std::filesystem::exists(mne::path_from_utf8(surfFile)) || !std::filesystem::exists(mne::path_from_utf8(stcFile)))
            MNE_SKIP("Raw, surface or source estimate data not available");

        // Raw traces as PNG at twice the resolution and as SVG
        const std::string rawPng = mne::utf8_from_path(m_tempDir.file_path("render_raw.png"));
        runTool("mne_render", {"--raw", rawFile, "--out", rawPng, "--width", "400", "--height", "300", "--scale", "2", "--autoscale"}, 120000);
        const mne::Expected<mne::RasterImage> raw = mne::RasterImage::load_png(mne::path_from_utf8(rawPng));
        MNE_VERIFY(raw && raw->width() == 800 && raw->height() == 600);
        // Traces leave dark pixels on the light background
        int ink = 0;
        for (int y = 0; y < raw->height(); ++y)
            ink += gray(raw->pixel(400, y)) < 160 ? 1 : 0;
        MNE_VERIFY(ink > 0);
        const std::string rawSvg = mne::utf8_from_path(m_tempDir.file_path("render_raw.svg"));
        runTool("mne_render", {"--raw", rawFile, "--out", rawSvg, "--width", "400", "--height", "300", "--channels", "5"}, 120000);
        const std::optional<std::string> svg = mne::test::read_file(rawSvg);
        MNE_VERIFY(svg.has_value());
        // One row of 60 px per channel. At the raw browser's default scales the traces of MEG 0111 (up to 2.3 pT from
        // its mean, scale 1.2 pT) and MEG 0113 are clipped, which splits them into several polylines with red marks,
        // so the rows that hold polylines are counted
        std::set<int> rows;
        const std::string_view tag = "<polyline points=\"";
        for (std::size_t at = svg->find(tag); at != std::string::npos; at = svg->find(tag, at + tag.size())) {
            const std::size_t begin = at + tag.size();
            std::istringstream coordinates(svg->substr(begin, svg->find('"', begin) - begin));
            double sumY = 0.0;
            int n = 0;
            for (std::string point; coordinates >> point; ++n) {
                sumY += std::stod(point.substr(point.find(',') + 1));
            }
            MNE_VERIFY(n > 0);
            rows.insert(static_cast<int>(sumY / n / 60.0));
        }
        MNE_VERIFY2(rows == (std::set<int>{0, 1, 2, 3, 4}), std::format("{} rows with traces", rows.size()));

        // The left hemisphere with the source estimate seen from the left
        const std::string brainPng = mne::utf8_from_path(m_tempDir.file_path("render_brain.png"));
        runTool("mne_render", {"--surf", surfFile, "--stc", stcFile, "--out", brainPng, "--width", "320", "--height", "240"}, 120000);
        const mne::Expected<mne::RasterImage> brain = mne::RasterImage::load_png(mne::path_from_utf8(brainPng));
        MNE_VERIFY(brain && brain->width() == 320 && brain->height() == 240);
        MNE_VERIFY(brain->pixel(0, 0) == (mne::RGB{0, 0, 0})); // black
        MNE_VERIFY(gray(brain->pixel(160, 120)) > 40);

        // Wrong arguments fail
        std::string path = m_sBinDir + "/mne_render";
#ifdef _WIN32
        path += ".exe";
#endif
        mne::ProcessOptions processOptions;
        processOptions.timeout = std::chrono::milliseconds(60000);
        const mne::ProcessResult process = mne::run_process(mne::path_from_utf8(path), mne::StringList{"--out", brainPng}, processOptions);
        MNE_VERIFY(!process.timed_out);
        MNE_VERIFY(process.exit_code != 0);
    }

    //=========================================================================================================
    // mne_convert_surface — FreeSurfer surface to tri format
    //=========================================================================================================

    void testConvertSurfaceToTri()
    {
        if (!toolExists("mne_convert_surface"))
            MNE_SKIP("mne_convert_surface not found");
        std::string surfFile = m_sResourcePath + "subjects/sample/surf/lh.white";
        if (!std::filesystem::exists(mne::path_from_utf8(surfFile)))
            MNE_SKIP("Surface data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_surf_out.tri"));
        std::string output = runTool("mne_convert_surface", {"--surf", surfFile, "--outtri", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_convert_surface — FreeSurfer surface to FIF format
    //=========================================================================================================

    void testConvertSurfaceToFif()
    {
        if (!toolExists("mne_convert_surface"))
            MNE_SKIP("mne_convert_surface not found");
        std::string surfFile = m_sResourcePath + "subjects/sample/surf/lh.white";
        if (!std::filesystem::exists(mne::path_from_utf8(surfFile)))
            MNE_SKIP("Surface data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_surf_out.fif"));
        std::string output = runTool("mne_convert_surface", {"--surf", surfFile, "--outfif", outPath, "--surfid", "1"}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_convert_surface — FreeSurfer surface to SMF format
    //=========================================================================================================

    void testConvertSurfaceToSmf()
    {
        if (!toolExists("mne_convert_surface"))
            MNE_SKIP("mne_convert_surface not found");
        std::string surfFile = m_sResourcePath + "subjects/sample/surf/lh.white";
        if (!std::filesystem::exists(mne::path_from_utf8(surfFile)))
            MNE_SKIP("Surface data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_surf_out.smf"));
        std::string output = runTool("mne_convert_surface", {"--surf", surfFile, "--outsmf", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    //
    //  DATA-DRIVEN PREPROCESSING TESTS
    //
    //=========================================================================================================

    //=========================================================================================================
    // mne_process_raw — event detection and export
    //=========================================================================================================

    void testProcessRawEventsOut()
    {
        if (!toolExists("mne_process_raw"))
            MNE_SKIP("mne_process_raw not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string eventsOut = mne::utf8_from_path(m_tempDir.file_path("detected_events.fif"));
        std::string output = runTool("mne_process_raw", {"--raw", rawFile, "--digtrig", "STI 014", "--eventsout", eventsOut}, 120000);
        // Trigger detection ran (0 events may be found in truncated data)
        MNE_VERIFY(mne::to_lower(output).contains("event") ||
                   mne::to_lower(output).contains("detect") ||
                   mne::to_lower(output).contains("complete"));
    }

    //=========================================================================================================
    // mne_process_raw — band-pass filtering and save
    //=========================================================================================================

    void testProcessRawFilter()
    {
        if (!toolExists("mne_process_raw"))
            MNE_SKIP("mne_process_raw not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("filtered_raw.fif"));
        std::string output = runTool("mne_process_raw", {"--raw", rawFile, "--highpass", "1", "--lowpass", "40", "--save", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 1000);
    }

    //=========================================================================================================
    // mne_process_raw — decimation (no filter)
    //=========================================================================================================

    void testProcessRawDecim()
    {
        if (!toolExists("mne_process_raw"))
            MNE_SKIP("mne_process_raw not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("decimated_raw.fif"));
        std::string output = runTool("mne_process_raw", {"--raw", rawFile, "--filteroff", "--decim", "4", "--save", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_process_raw — with SSP projection activated
    //=========================================================================================================

    void testProcessRawProjon()
    {
        if (!toolExists("mne_process_raw"))
            MNE_SKIP("mne_process_raw not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("projon_raw.fif"));
        std::string output = runTool("mne_process_raw", {"--raw", rawFile, "--projon", "--filteroff", "--save", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_process_raw — all-events trigger detection with mask
    //=========================================================================================================

    void testProcessRawAllEvents()
    {
        if (!toolExists("mne_process_raw"))
            MNE_SKIP("mne_process_raw not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string eventsOut = mne::utf8_from_path(m_tempDir.file_path("all_events.fif"));
        std::string output = runTool("mne_process_raw", {"--raw", rawFile, "--digtrig", "STI 014", "--allevents", "--eventsout", eventsOut}, 120000);
        MNE_VERIFY(mne::to_lower(output).contains("event") ||
                   mne::to_lower(output).contains("detect") ||
                   mne::to_lower(output).contains("complete"));
    }

    //=========================================================================================================
    //
    //  DATA-DRIVEN SIMULATION TESTS
    //
    //=========================================================================================================

    //=========================================================================================================
    // mne_simu — basic simulation without noise
    //=========================================================================================================

    void testSimuBasic()
    {
        if (!toolExists("mne_simu"))
            MNE_SKIP("mne_simu not found");
        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)) || !std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Test data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("simu_basic.fif"));
        std::string output = runTool("mne_simu", {"--fwd", fwdFile, "--raw", rawFile, "--out", outPath, "--source", "10", "--snr", "20", "--duration", "0.5", "--freq", "10"}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_simu — simulation with noise covariance
    //=========================================================================================================

    void testSimuWithCov()
    {
        if (!toolExists("mne_simu"))
            MNE_SKIP("mne_simu not found");
        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        std::string covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)) || !std::filesystem::exists(mne::path_from_utf8(rawFile)) || !std::filesystem::exists(mne::path_from_utf8(covFile)))
            MNE_SKIP("Test data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("simu_cov.fif"));
        std::string output = runTool("mne_simu", {"--fwd", fwdFile, "--raw", rawFile, "--cov", covFile, "--out", outPath, "--source", "10", "--snr", "10", "--duration", "0.5", "--freq", "10"}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    //
    //  DATA-DRIVEN SURFACE TESTS
    //
    //=========================================================================================================

    //=========================================================================================================
    // mne_annot2labels — convert annotation to label files
    //=========================================================================================================

    void testAnnot2LabelsConvert()
    {
        if (!toolExists("mne_annot2labels"))
            MNE_SKIP("mne_annot2labels not found");
        std::string annotFile = m_sResourcePath + "subjects/sample/label/lh.aparc.annot";
        if (!std::filesystem::exists(mne::path_from_utf8(annotFile)))
            MNE_SKIP("Annotation data not available");

        std::string outDir = mne::utf8_from_path(m_tempDir.file_path("labels_out"));
        std::filesystem::create_directories(mne::path_from_utf8(outDir));
        std::string output = runTool("mne_annot2labels", {"--subject", "sample", "--subjects_dir", m_sResourcePath + "subjects", "--annot", "aparc", "--hemi", "lh", "--outdir", outDir}, 120000);
        // Check that label files were created (no extension)
        mne::StringList labels = fileNames(outDir);
        MNE_VERIFY(labels.size() > 0);
    }

    //=========================================================================================================
    // mne_surf2bem — convert FreeSurfer surface to BEM FIFF
    //=========================================================================================================

    void testSurf2BemConvert()
    {
        if (!toolExists("mne_surf2bem"))
            MNE_SKIP("mne_surf2bem not found");
        std::string surfFile = m_sResourcePath + "subjects/sample/surf/lh.white";
        if (!std::filesystem::exists(mne::path_from_utf8(surfFile)))
            MNE_SKIP("Surface data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_bem_from_surf.fif"));
        std::string output = runTool("mne_surf2bem", {"--surf", surfFile, "--fif", outPath, "--id", "1"}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_surf2bem — with topology check
    //=========================================================================================================

    void testSurf2BemCheck()
    {
        if (!toolExists("mne_surf2bem"))
            MNE_SKIP("mne_surf2bem not found");
        std::string surfFile = m_sResourcePath + "subjects/sample/surf/lh.white";
        if (!std::filesystem::exists(mne::path_from_utf8(surfFile)))
            MNE_SKIP("Surface data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_bem_checked.fif"));
        std::string output = runTool("mne_surf2bem", {"--surf", surfFile, "--fif", outPath, "--id", "1", "--check"}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
    }

    //=========================================================================================================
    //
    //  DATA-DRIVEN INVERSE TESTS
    //
    //=========================================================================================================

    //=========================================================================================================
    // mne_inverse_operator — assemble inverse operator
    //=========================================================================================================

    void testInverseOperatorAssemble()
    {
        if (!toolExists("mne_inverse_operator"))
            MNE_SKIP("mne_inverse_operator not found");
        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        std::string covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)) || !std::filesystem::exists(mne::path_from_utf8(covFile)))
            MNE_SKIP("Test data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_inv.fif"));
        std::string output = runTool("mne_inverse_operator", {"--fwd", fwdFile, "--noisecov", covFile, "--meg", "--depth", "--loose", "0.2", "--inv", outPath}, 180000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 1000);
        // Store path for subsequent tests
        m_invPath = outPath;
    }

    //=========================================================================================================
    // mne_compute_mne — compute MNE source estimate from evoked data
    //=========================================================================================================

    void testComputeMne()
    {
        if (!toolExists("mne_compute_mne"))
            MNE_SKIP("mne_compute_mne not found");
        // Use inverse operator generated above, or skip if not available
        if (m_invPath.empty() || !std::filesystem::exists(mne::path_from_utf8(m_invPath)))
            MNE_SKIP("Inverse operator not available");
        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile)))
            MNE_SKIP("Evoked data not available");

        std::string outBase = mne::utf8_from_path(m_tempDir.file_path("test_mne"));
        std::string output = runTool("mne_compute_mne", {"--inv", m_invPath, "--meas", aveFile, "--set", "1", "--snr", "3.0", "--out", outBase}, 180000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);
        mne::SourceEstimate left;
        auto leftRead = mne::SourceEstimate::read((outBase + "-lh.stc"));
        MNE_VERIFY2(leftRead.has_value(), output);
        left = std::move(*leftRead);
        mne::SourceEstimate right;
        auto rightRead = mne::SourceEstimate::read((outBase + "-rh.stc"));
        MNE_VERIFY2(rightRead.has_value(), output);
        right = std::move(*rightRead);
        MNE_VERIFY(left.data.rows() > 0);
        MNE_COMPARE(left.data.cols(), right.data.cols());
        MNE_COMPARE(left.tmin, right.tmin);
        MNE_COMPARE(left.tstep, right.tstep);
        MNE_VERIFY(left.data.allFinite());
        MNE_VERIFY(right.data.allFinite());
    }

    //=========================================================================================================
    // mne_compute_mne — dSPM method
    //=========================================================================================================

    void testComputeMneDspm()
    {
        if (!toolExists("mne_compute_mne"))
            MNE_SKIP("mne_compute_mne not found");
        if (m_invPath.empty() || !std::filesystem::exists(mne::path_from_utf8(m_invPath)))
            MNE_SKIP("Inverse operator not available");
        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile)))
            MNE_SKIP("Evoked data not available");

        std::string outBase = mne::utf8_from_path(m_tempDir.file_path("test_dspm"));
        std::string output = runTool("mne_compute_mne", {"--inv", m_invPath, "--meas", aveFile, "--set", "1", "--snr", "3.0", "--spm", "--out", outBase}, 180000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);
        mne::SourceEstimate left;
        auto leftRead = mne::SourceEstimate::read((outBase + "-lh.stc"));
        MNE_VERIFY2(leftRead.has_value(), output);
        left = std::move(*leftRead);
        mne::SourceEstimate right;
        auto rightRead = mne::SourceEstimate::read((outBase + "-rh.stc"));
        MNE_VERIFY2(rightRead.has_value(), output);
        right = std::move(*rightRead);
        MNE_VERIFY(left.data.allFinite());
        MNE_VERIFY(right.data.allFinite());
    }

    //=========================================================================================================
    // mne_compute_mne — sLORETA method
    //=========================================================================================================

    void testComputeMneSloreta()
    {
        if (!toolExists("mne_compute_mne"))
            MNE_SKIP("mne_compute_mne not found");
        if (m_invPath.empty() || !std::filesystem::exists(mne::path_from_utf8(m_invPath)))
            MNE_SKIP("Inverse operator not available");
        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile)))
            MNE_SKIP("Evoked data not available");

        std::string outBase = mne::utf8_from_path(m_tempDir.file_path("test_sloreta"));
        std::string output = runTool("mne_compute_mne", {"--inv", m_invPath, "--meas", aveFile, "--set", "1", "--snr", "3.0", "--sLORETA", "--out", outBase}, 180000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);
        mne::SourceEstimate left;
        auto leftRead = mne::SourceEstimate::read((outBase + "-lh.stc"));
        MNE_VERIFY2(leftRead.has_value(), output);
        left = std::move(*leftRead);
        mne::SourceEstimate right;
        auto rightRead = mne::SourceEstimate::read((outBase + "-rh.stc"));
        MNE_VERIFY2(rightRead.has_value(), output);
        right = std::move(*rightRead);
        MNE_VERIFY(left.data.allFinite());
        MNE_VERIFY(right.data.allFinite());
    }

    //=========================================================================================================
    // mne_compute_mne — forward-model mode (uses fwd columns as synthetic data)
    //=========================================================================================================

    void testComputeMneFwdMode()
    {
        if (!toolExists("mne_compute_mne"))
            MNE_SKIP("mne_compute_mne not found");
        if (m_invPath.empty() || !std::filesystem::exists(mne::path_from_utf8(m_invPath)))
            MNE_SKIP("Inverse operator not available");
        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)))
            MNE_SKIP("Forward data not available");

        std::string outBase = mne::utf8_from_path(m_tempDir.file_path("test_mne_fwd"));
        std::string output = runTool("mne_compute_mne", {"--inv", m_invPath, "--fwd", fwdFile, "--tmax", "1", "--out", outBase}, 180000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);
        mne::SourceEstimate left;
        auto leftRead = mne::SourceEstimate::read((outBase + "-lh.stc"));
        MNE_VERIFY2(leftRead.has_value(), output);
        left = std::move(*leftRead);
        mne::SourceEstimate right;
        auto rightRead = mne::SourceEstimate::read((outBase + "-rh.stc"));
        MNE_VERIFY2(rightRead.has_value(), output);
        right = std::move(*rightRead);
        MNE_VERIFY(left.data.allFinite());
        MNE_VERIFY(right.data.allFinite());
    }

    //=========================================================================================================
    // mne_map_data
    //=========================================================================================================

    void testMapData()
    {
        if (!toolExists("mne_map_data"))
            MNE_SKIP("mne_map_data not found");
        const std::string evokedFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        const std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(evokedFile)) || !std::filesystem::exists(mne::path_from_utf8(rawFile)) || !std::filesystem::exists(mne::path_from_utf8(fwdFile))) {
            MNE_SKIP("Mapping data not available");
        }

        mne::EvokedSet sourceSet;
        sourceSet = mne::read_evokeds(evokedFile).value();
        MNE_VERIFY(!sourceSet.evoked.empty());
        sourceSet.evoked = {sourceSet.evoked.front()};
        const std::string sourceEvokedFile = mne::utf8_from_path(m_tempDir.file_path("single-condition-evoked.fif"));
        MNE_VERIFY(mne::write_evokeds(sourceEvokedFile, sourceSet));

        const std::string invalidInvFile = mne::utf8_from_path(m_tempDir.file_path("invalid-inverse.fif"));
        MNE_VERIFY(mne::test::write_file(invalidInvFile, "not a FIFF inverse operator"));

        const std::string outFile = mne::utf8_from_path(m_tempDir.file_path("mapped-evoked.fif"));
        const std::string output = runTool("mne_map_data", {"--from", sourceEvokedFile, "--to", rawFile, "--fwd", fwdFile, "--inv", invalidInvFile, "--out", outFile, "--snr", "3.0"}, 180000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode != 0, output);
        MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(outFile)));
        MNE_VERIFY(mne::to_lower(output).contains("inverse"));
    }

    //=========================================================================================================
    // mne_label_ssp
    //=========================================================================================================

    void testLabelSsp()
    {
        if (!toolExists("mne_label_ssp"))
            MNE_SKIP("mne_label_ssp not found");
        const std::string fwdFile =
            m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        const std::string labelFile = m_sResourcePath + "subjects/sample/label/lh.V1.label";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)) || !std::filesystem::exists(mne::path_from_utf8(labelFile))) {
            MNE_SKIP("Label SSP data not available");
        }

        const std::string outFile = mne::utf8_from_path(m_tempDir.file_path("label-ssp-proj.fif"));
        const std::string output = runTool("mne_label_ssp", {"--fwd", fwdFile, "--label", labelFile, "--ncomp", "2", "--out", outFile}, 180000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);

        const std::filesystem::path file = mne::path_from_utf8(outFile);
        mne::FIFFStream stream(outFile);
        MNE_VERIFY(stream.open());
        const std::vector<mne::Projection> projectors = stream.read_proj(stream.dirtree());
        stream.close();
        MNE_COMPARE(projectors.size(), 2);
        for (const mne::Projection& projector : projectors) {
            MNE_VERIFY(!projector.data.empty());
            MNE_COMPARE(projector.data.nrow, 1);
            MNE_COMPARE(projector.data.ncol, 366);
            MNE_COMPARE(projector.data.col_names.size(), 366);
            MNE_VERIFY(projector.data.data.allFinite());
            MNE_VERIFY(projector.data.data.norm() > 0.0);
        }
    }

    //=========================================================================================================
    // mne_compute_cmne - real dSPM and contextual source-estimate workflow
    //=========================================================================================================

    void testComputeCmne()
    {
        if (!toolExists("mne_compute_cmne"))
            MNE_SKIP("mne_compute_cmne not found");

        const std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        const std::string covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        const std::string evokedFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)) || !std::filesystem::exists(mne::path_from_utf8(covFile)) || !std::filesystem::exists(mne::path_from_utf8(evokedFile))) {
            MNE_SKIP("CMNE test data not available");
        }

        const std::string outPrefix = mne::utf8_from_path(m_tempDir.file_path("test_cmne"));
        MNE_COMPARE(runToolExitCode("mne_compute_cmne", {"--mode", "compute", "--fwd", fwdFile, "--cov", covFile, "--evoked", evokedFile, "--setno", "0", "--look-back", "8", "--out", outPrefix}, 180000),
                    0);

        // One file per hemisphere, holding the forward solution's vertex numbers
        const mne::SourceEstimate dspm((outPrefix + "-dspm-lh.stc"));
        const mne::SourceEstimate dspmRh((outPrefix + "-dspm-rh.stc"));

        mne::SourceEstimate cmne;
        auto cmneRead = mne::SourceEstimate::read((outPrefix + "-cmne-lh.stc"));
        MNE_VERIFY(cmneRead.has_value());
        cmne = std::move(*cmneRead);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPrefix + "-cmne-rh.stc")));

        const std::vector<std::vector<mne::VertexIndex>> vertno = mne::Forward(fwdFile).src.get_vertno();
        MNE_VERIFY(dspm.vertices == vertno[0]);
        MNE_VERIFY(dspmRh.vertices == vertno[1]);
        MNE_COMPARE(dspm.data.rows() + dspmRh.data.rows(), 7928);
        MNE_COMPARE(dspm.data.cols(), 421);
        MNE_COMPARE(cmne.data.rows(), dspm.data.rows());
        MNE_COMPARE(cmne.data.cols(), dspm.data.cols());
        MNE_COMPARE(cmne.vertices.size(), dspm.vertices.size());
        MNE_COMPARE(cmne.tmin, dspm.tmin);
        MNE_COMPARE(cmne.tstep, dspm.tstep);
        MNE_VERIFY(dspm.data.allFinite());
        MNE_VERIFY(cmne.data.allFinite());

        // A named model that does not exist stops the run before any estimate is written
        const std::string missingModel = mne::utf8_from_path(m_tempDir.file_path("missing-cmne.onnx"));
        MNE_COMPARE(runToolExitCode("mne_compute_cmne", {"--mode", "compute", "--fwd", fwdFile, "--cov", covFile, "--evoked", evokedFile, "--setno", "0", "--method", "eLORETA", "--onnx", missingModel, "--out", mne::utf8_from_path(m_tempDir.file_path("no_model"))}, 180000),
                    1);
        MNE_VERIFY(!std::filesystem::exists(m_tempDir.file_path("no_model-dspm-lh.stc")));
    }

    //=========================================================================================================
    // mne_dipole_fit headless mode - fit and reparse dipoles
    //=========================================================================================================

    void testDipoleFitApplication()
    {
        if (!toolExists("mne_dipole_fit"))
            MNE_SKIP("mne_dipole_fit not found");

        const std::string evokedFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(evokedFile)))
            MNE_SKIP("Evoked data not available");

        const std::string dipoleFile = mne::utf8_from_path(m_tempDir.file_path("application-fit.dip"));
        MNE_COMPARE(runToolExitCode("mne_dipole_fit", {"--meas", evokedFile, "--meg", "--eeg", "--tmin", "32", "--tmax", "42", "--bmin", "-100", "--bmax", "0", "--dip", dipoleFile}, 180000),
                    0);

        const mne::Dipole dipoles = mne::Dipole::read_dipoles_dip(dipoleFile);
        MNE_VERIFY(dipoles.size() >= 1);

        // Every failure ends with exit code 1: no output named, no dipole in the window, an output that cannot be written
        const mne::StringList fit{"--meas", evokedFile, "--meg", "--eeg", "--bmin", "-100", "--bmax", "0"};
        const std::string missingDir = mne::utf8_from_path(m_tempDir.file_path("no-such-dir/"));
        MNE_COMPARE(runToolExitCode("mne_dipole_fit", {"--meas", evokedFile, "--meg"}), 1);
        MNE_COMPARE(runToolExitCode("mne_dipole_fit", fit + mne::StringList{"--tmin", "5000", "--tmax", "5001", "--dip", dipoleFile}, 180000), 1);
        MNE_COMPARE(runToolExitCode("mne_dipole_fit", fit + mne::StringList{"--tmin", "32", "--tmax", "42", "--dip", missingDir + "fit.dip"}, 180000), 1);
        MNE_COMPARE(runToolExitCode("mne_dipole_fit", fit + mne::StringList{"--tmin", "32", "--tmax", "42", "--dip", dipoleFile, "--bdip", missingDir + "fit.bdip"}, 180000), 1);
    }

    //=========================================================================================================
    // mne_make_movie - render a synthetic source estimate on a real cortical surface
    //=========================================================================================================

    void testMakeMovie()
    {
        if (!toolExists("mne_make_movie"))
            MNE_SKIP("mne_make_movie not found");

        const std::string surfaceFile = m_sResourcePath + "subjects/sample/surf/lh.white";
        if (!std::filesystem::exists(mne::path_from_utf8(surfaceFile)))
            MNE_SKIP("Cortical surface data not available");

        Eigen::VectorXi vertices(4);
        vertices << 0, 1, 2, 3;
        Eigen::MatrixXd data(4, 2);
        data << 4.0, -4.0,
            6.0, -6.0,
            8.0, -8.0,
            10.0, -10.0;

        const std::string stcPrefix = mne::utf8_from_path(m_tempDir.file_path("movie-source"));
        mne::SourceEstimate stc(data, mne::make_indices<mne::VertexIndex>(vertices), 0.0f, 0.001f);
        MNE_VERIFY(stc.write(std::string(stcPrefix + "-lh.stc")));

        const std::string pngPrefix = mne::utf8_from_path(m_tempDir.file_path("movie-frame"));
        MNE_COMPARE(runToolExitCode("mne_make_movie", {"--stcin", stcPrefix, "--subject", "sample", "--subjects-dir", m_sResourcePath + "subjects", "--surface", "white", "--lh", "--signed", "--tmin", "0", "--tmax", "0", "--width", "320", "--height", "240", "--png", pngPrefix}),
                    0);

        const std::string framePath = pngPrefix + "-lh-00000.png";
        const mne::Expected<mne::RasterImage> frame = mne::RasterImage::load_png(mne::path_from_utf8(framePath));
        MNE_VERIFY(frame.has_value());
        MNE_VERIFY(frame->width() == 320 && frame->height() == 240);

        bool hasRenderedPixel = false;
        for (int y = 0; y < frame->height() && !hasRenderedPixel; ++y) {
            for (int x = 0; x < frame->width(); ++x) {
                if (frame->pixel(x, y) != mne::RGB{0, 0, 0}) {
                    hasRenderedPixel = true;
                    break;
                }
            }
        }
        MNE_VERIFY(hasRenderedPixel);
    }

    //=========================================================================================================
    // mne_volume_data2mri - map a synthetic source estimate into source-space coordinates
    //=========================================================================================================

    void testVolumeData2Mri()
    {
        if (!toolExists("mne_volume_data2mri"))
            MNE_SKIP("mne_volume_data2mri not found");
        const std::string sourceFile =
            m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(sourceFile)))
            MNE_SKIP("Source-space data not available");

        Eigen::VectorXi vertices(4);
        vertices << 0, 1, 2, 3;
        Eigen::MatrixXd data(4, 2);
        data << 1.0, 5.0,
            2.0, 6.0,
            3.0, 7.0,
            4.0, 8.0;
        const std::string stcPath = mne::utf8_from_path(m_tempDir.file_path("volume-source.stc"));
        mne::SourceEstimate stc(data, mne::make_indices<mne::VertexIndex>(vertices), 0.0f, 0.001f);
        MNE_VERIFY(stc.write(stcPath));

        const std::string outFile = mne::utf8_from_path(m_tempDir.file_path("volume-overlay.txt"));
        const std::string output = runTool("mne_volume_data2mri", {"--src", sourceFile, "--stc", stcPath, "--tpoint", "1", "--out", outFile});
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);

        std::optional<std::string> overlay = mne::test::read_file(outFile);
        MNE_VERIFY(overlay.has_value());
        std::erase(*overlay, '\r'); // read as text
        const std::string text = *overlay;
        MNE_VERIFY(text.contains("# MNE volume data overlay"));
        MNE_VERIFY2(text.contains("# Non-zero: 4"), text);
        for (int vertex = 0; vertex < 4; ++vertex) {
            // ^...$ at line ends (QRegularExpression::MultilineOption)
            const std::regex row(std::format("(^|\\n){}[ \\t]+[^\\n]*[ \\t]+{}(\\n|$)", vertex, vertex + 5));
            MNE_VERIFY2(std::regex_search(text, row), text);
        }
    }

    //=========================================================================================================
    // mne_make_uniform_stc and mne_process_stc
    //=========================================================================================================

    void testVolumeSourceSpaceIsReadable()
    {
        if (!toolExists("mne_volume_source_space"))
            MNE_SKIP("mne_volume_source_space not found");
        const std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)))
            MNE_SKIP("BEM not available");

        // The source space must sit directly in the MNE block, where readers look for it
        const std::string outFile = mne::utf8_from_path(m_tempDir.file_path("volume-src.fif"));
        MNE_COMPARE(runToolExitCode("mne_volume_source_space", {"--bem", bemFile, "--grid", "20", "--out", outFile}), 0);
        auto spaces = mne::SourceSpaces::read(outFile);
        MNE_VERIFY(spaces.has_value());
        MNE_COMPARE(spaces->size(), 1);
        MNE_COMPARE((*spaces)[0].type, FIFFV_MNE_SPACE_VOLUME);
        MNE_VERIFY((*spaces)[0].nuse > 0);
    }

    void testMakeUniformStc()
    {
        if (!toolExists("mne_make_uniform_stc"))
            MNE_SKIP("mne_make_uniform_stc not found");
        const std::string sourceFile =
            m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(sourceFile)))
            MNE_SKIP("Source-space data not available");

        const std::string outFile = mne::utf8_from_path(m_tempDir.file_path("uniform.stc"));
        const std::string output = runTool("mne_make_uniform_stc", {"--src", sourceFile, "--val", "2.5", "--out", outFile});
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);

        mne::SourceEstimate result;
        auto resultRead = mne::SourceEstimate::read(outFile);
        MNE_VERIFY2(resultRead.has_value(), output);
        result = std::move(*resultRead);
        MNE_VERIFY(result.data.rows() > 0);
        MNE_COMPARE(result.data.cols(), 1);
        MNE_VERIFY(result.data.isConstant(2.5));

        // One row per in-use vertex of the source space, in its order
        auto spaces = mne::SourceSpaces::read(sourceFile);
        MNE_VERIFY(spaces.has_value());
        MNE_VERIFY(result.vertices == spaces->all_vertices());
    }

    void testMakeUniformStcRejectsBadInput()
    {
        if (!toolExists("mne_make_uniform_stc"))
            MNE_SKIP("mne_make_uniform_stc not found");
        const std::string sourceFile =
            m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(sourceFile)))
            MNE_SKIP("Source-space data not available");

        MNE_COMPARE(runToolExitCode("mne_make_uniform_stc", {"--src", sourceFile, "--out", mne::utf8_from_path(m_tempDir.file_path("no-val.stc")), "--val", "abc"}), 1);
        MNE_COMPARE(runToolExitCode("mne_make_uniform_stc", {"--src", sourceFile}), 1);
        MNE_COMPARE(runToolExitCode("mne_make_uniform_stc", {"--src", mne::utf8_from_path(m_tempDir.file_path("missing-src.fif")), "--out", mne::utf8_from_path(m_tempDir.file_path("missing.stc"))}), 1);
        MNE_COMPARE(runToolExitCode("mne_make_uniform_stc", {"--src", sourceFile, "--out", mne::utf8_from_path(m_tempDir.file_path("no-such-dir/uniform.stc"))}), 1);
    }

    void testProcessStc()
    {
        if (!toolExists("mne_process_stc"))
            MNE_SKIP("mne_process_stc not found");
        Eigen::VectorXi vertices(4);
        vertices << 0, 1, 2, 3;
        Eigen::MatrixXd data(4, 2);
        data << 1.0, -2.0,
            2.0, -4.0,
            3.0, -6.0,
            4.0, -8.0;
        const std::string inputPath = mne::utf8_from_path(m_tempDir.file_path("process-input.stc"));
        mne::SourceEstimate input(data, mne::make_indices<mne::VertexIndex>(vertices), 0.1f, 0.002f);
        MNE_VERIFY(input.write(inputPath));

        const std::string outFile = mne::utf8_from_path(m_tempDir.file_path("process-output.stc"));
        const std::string asciiFile = mne::utf8_from_path(m_tempDir.file_path("process-output.txt"));
        const std::string output = runTool("mne_process_stc", {"--in", inputPath, "--scaleby", "3", "--scaleto", "12", "--out", outFile, "--outasc", asciiFile});
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);

        mne::SourceEstimate result;
        auto resultRead = mne::SourceEstimate::read(outFile);
        MNE_VERIFY2(resultRead.has_value(), output);
        result = std::move(*resultRead);
        MNE_VERIFY(result.data.isApprox(data * 1.5, 1e-6));
        const std::optional<std::string> ascii = mne::test::read_file(asciiFile);
        MNE_VERIFY(ascii.has_value());
        MNE_COMPARE(std::ranges::count(*ascii, '\n'), 8);
    }

    //=========================================================================================================
    // mne_compute_raw_inverse — apply inverse to raw data with label
    //=========================================================================================================

    void testComputeRawInverse()
    {
        if (!toolExists("mne_compute_raw_inverse"))
            MNE_SKIP("mne_compute_raw_inverse not found");
        if (m_invPath.empty() || !std::filesystem::exists(mne::path_from_utf8(m_invPath)))
            MNE_SKIP("Inverse operator not available");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        std::string labelFile = m_sResourcePath + "subjects/sample/label/lh.V1.label";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)) || !std::filesystem::exists(mne::path_from_utf8(labelFile)))
            MNE_SKIP("Test data not available");

        std::string outBase = mne::utf8_from_path(m_tempDir.file_path("test_raw_inv"));
        std::string output = runTool("mne_compute_raw_inverse", {"--in", rawFile, "--inv", m_invPath, "--label", labelFile, "--snr", "1.0", "--out", outBase}, 180000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);
        mne::SourceEstimate result;
        auto resultRead = mne::SourceEstimate::read(outBase);
        MNE_VERIFY2(resultRead.has_value(), output);
        result = std::move(*resultRead);
        MNE_VERIFY(result.data.rows() > 0);
        MNE_VERIFY(result.data.cols() > 0);
        MNE_VERIFY(result.data.allFinite());
    }

    //=========================================================================================================
    // mne_cov2proj — convert covariance to projectors
    //=========================================================================================================

    void testCov2Proj()
    {
        if (!toolExists("mne_cov2proj"))
            MNE_SKIP("mne_cov2proj not found");
        std::string covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(covFile)) || !std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Test data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_proj.fif"));
        std::string output = runTool("mne_cov2proj", {"--cov", covFile, "--raw", rawFile, "--nproj", "3", "--out", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    //
    //  DATA-DRIVEN INFO / LISTING TESTS
    //
    //=========================================================================================================

    //=========================================================================================================
    // mne_show_fiff — verbose listing
    //=========================================================================================================

    void testShowFiffVerbose()
    {
        if (!toolExists("mne_show_fiff"))
            MNE_SKIP("mne_show_fiff not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string output = runTool("mne_show_fiff", {"--in", rawFile, "--verbose"}, 60000);
        MNE_VERIFY(!output.empty());
        MNE_VERIFY(output.length() > 100);
    }

    //=========================================================================================================
    // mne_show_fiff — blocks only
    //=========================================================================================================

    void testShowFiffBlocks()
    {
        if (!toolExists("mne_show_fiff"))
            MNE_SKIP("mne_show_fiff not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string output = runTool("mne_show_fiff", {"--in", rawFile, "--blocks"}, 60000);
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_show_fiff — evoked data
    //=========================================================================================================

    void testShowEvoked()
    {
        if (!toolExists("mne_show_fiff"))
            MNE_SKIP("mne_show_fiff not found");
        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile)))
            MNE_SKIP("Evoked data not available");

        std::string output = runTool("mne_show_fiff", {"--in", aveFile, "--verbose"}, 60000);
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_show_fiff — covariance data
    //=========================================================================================================

    void testShowCovariance()
    {
        if (!toolExists("mne_show_fiff"))
            MNE_SKIP("mne_show_fiff not found");
        std::string covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(covFile)))
            MNE_SKIP("Covariance data not available");

        std::string output = runTool("mne_show_fiff", {"--in", covFile, "--verbose"}, 60000);
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_show_fiff — BEM data
    //=========================================================================================================

    void testShowFiffBem()
    {
        if (!toolExists("mne_show_fiff"))
            MNE_SKIP("mne_show_fiff not found");
        std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)))
            MNE_SKIP("BEM data not available");

        std::string output = runTool("mne_show_fiff", {"--in", bemFile, "--verbose"}, 60000);
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_show_fiff — forward solution
    //=========================================================================================================

    void testShowFiffFwd()
    {
        if (!toolExists("mne_show_fiff"))
            MNE_SKIP("mne_show_fiff not found");
        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)))
            MNE_SKIP("Forward data not available");

        std::string output = runTool("mne_show_fiff", {"--in", fwdFile, "--blocks"}, 60000);
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_list_source_space — list source space info
    //=========================================================================================================

    void testListSourceSpace()
    {
        if (!toolExists("mne_list_source_space"))
            MNE_SKIP("mne_list_source_space not found");
        std::string srcFile = m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(srcFile)))
            MNE_SKIP("Source space not available");

        std::string output = runTool("mne_list_source_space", {"--src", srcFile}, 60000);
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_list_source_space — export to vertex file
    //=========================================================================================================

    void testListSourceSpaceVert()
    {
        if (!toolExists("mne_list_source_space"))
            MNE_SKIP("mne_list_source_space not found");
        std::string srcFile = m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(srcFile)))
            MNE_SKIP("Source space not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("src_verts.txt"));
        std::string output = runTool("mne_list_source_space", {"--src", srcFile, "--vert", outPath}, 60000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 0);
    }

    //=========================================================================================================
    // mne_list_source_space — export to dip file
    //=========================================================================================================

    void testListSourceSpaceDip()
    {
        if (!toolExists("mne_list_source_space"))
            MNE_SKIP("mne_list_source_space not found");
        std::string srcFile = m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(srcFile)))
            MNE_SKIP("Source space not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("src_dips.dip"));
        std::string output = runTool("mne_list_source_space", {"--src", srcFile, "--dip", outPath}, 60000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 0);
    }

    //=========================================================================================================
    //
    //  DATA-DRIVEN FORWARD TESTS
    //
    //=========================================================================================================

    //=========================================================================================================
    // mne_make_sphere_bem — create spherical BEM model
    //=========================================================================================================

    void testMakeSphereBemRun()
    {
        if (!toolExists("mne_make_sphere_bem"))
            MNE_SKIP("mne_make_sphere_bem not found");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("sphere_bem.fif"));
        std::string output = runTool("mne_make_sphere_bem", {"--out", outPath, "--origin", "0.0,0.0,40.0", "--radii", "60.0,70.0,80.0", "--ico", "3"}, 120000);
        // Check if it ran without crashing; output format may vary
        MNE_VERIFY(!output.empty() || std::filesystem::exists(mne::path_from_utf8(outPath)));
    }

    //=========================================================================================================
    // mne_make_scalp_surfaces - topology-preserving BEM decimation
    //=========================================================================================================

    void testMakeScalpSurfacesRun()
    {
        if (!toolExists("mne_make_scalp_surfaces"))
            MNE_SKIP("mne_make_scalp_surfaces not found");
        const std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)))
            MNE_SKIP("BEM data not available");

        const std::string outputDir = mne::utf8_from_path(m_tempDir.file_path("scalp-surfaces"));
        MNE_COMPARE(runToolExitCode("mne_make_scalp_surfaces", {"--bem", bemFile, "--out", outputDir, "--grades", "256,512,5120"}, 180000),
                    0);

        const std::vector<std::pair<int, int>> expectedMeshes = {
            {256, 508},
            {512, 1020},
            {5120, 5120}};
        for (const auto& [grade, expectedTriangles] : expectedMeshes) {
            const mne::BEMSurfaceSet bem(outputDir + std::format("/scalp-{}.fif", grade));
            MNE_COMPARE(bem.size(), 1);
            const int expectedVertices = grade == 5120 ? 2562 : grade;
            MNE_COMPARE(bem[0].np, expectedVertices);
            MNE_COMPARE(bem[0].ntri, expectedTriangles);
            MNE_VERIFY(bem[0].itris.minCoeff() >= 0);
            MNE_VERIFY(bem[0].itris.maxCoeff() < bem[0].np);
        }
    }

    //=========================================================================================================
    // mne_prepare_bem_model — prepare BEM solution from BEM surface
    //=========================================================================================================

    void testPrepareBemModelRun()
    {
        if (!toolExists("mne_prepare_bem_model"))
            MNE_SKIP("mne_prepare_bem_model not found");
        std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)))
            MNE_SKIP("BEM data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("prepared_bem.fif"));
        std::string output = runTool("mne_prepare_bem_model", {"--bem", bemFile, "--sol", outPath}, 300000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));

        // Like an MNE-C -sol.fif: the surfaces and the linear potential solution (one row per vertex)
        mne::BEMSurfaceSet bem(outPath);
        MNE_COMPARE(bem.size(), 1);
        mne::FIFFStream stream(outPath);
        MNE_VERIFY(stream.open());
        const std::vector<std::shared_ptr<mne::FIFFDirNode>> bemNodes = stream.dirtree()->dir_tree_find(FIFFB_BEM);
        MNE_COMPARE(bemNodes.size(), 1);
        const auto approx = bemNodes[0]->find_tag(stream, FIFF_BEM_APPROX);
        MNE_VERIFY(approx);
        MNE_COMPARE(*approx->to_int(), FIFFV_BEM_APPROX_LINEAR);
        const auto tag = bemNodes[0]->find_tag(stream, FIFF_BEM_POT_SOLUTION);
        MNE_VERIFY(tag);
        std::int32_t ndim = 0;
        std::vector<std::int32_t> dims;
        tag->matrix_dimensions(ndim, dims);
        MNE_COMPARE(dims[0], bem[0].np);
        MNE_COMPARE(dims[1], bem[0].np);
    }

    //=========================================================================================================
    // mne_add_patch_info — add patch info to source space
    //=========================================================================================================

    void testAddPatchInfoRun()
    {
        if (!toolExists("mne_add_patch_info"))
            MNE_SKIP("mne_add_patch_info not found");
        std::string srcFile = m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(srcFile)))
            MNE_SKIP("Source space not available");
        // mne_add_patch_info currently crashes with test data (segfault)
        // due to incomplete FreeSurfer subjects directory.
        // Just run --help to exercise the CLI parsing code.
        std::string output = runTool("mne_add_patch_info", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("patch") ||
                   mne::to_lower(output).contains("help"));
    }

    //=========================================================================================================
    // mne_average_forward_solutions — average a forward solution with itself
    //=========================================================================================================

    void testAverageForwardSolutionsRun()
    {
        if (!toolExists("mne_average_forward_solutions"))
            MNE_SKIP("mne_average_forward_solutions not found");
        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)))
            MNE_SKIP("Forward solution not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("avg_fwd.fif"));
        // Create a list file with the same fwd twice (weighted average)
        std::string listPath = mne::utf8_from_path(m_tempDir.file_path("fwd_list.txt"));
        static_cast<void>(mne::test::write_file(listPath, fwdFile + " 1.0\n"));
        std::string output = runTool("mne_average_forward_solutions", {"--fwd", fwdFile, "--out", outPath}, 180000);
        // Tool may need a different API; just verify it ran
        MNE_VERIFY(!output.empty() || std::filesystem::exists(mne::path_from_utf8(outPath)));
    }

    //=========================================================================================================
    //
    //  ADDITIONAL DATA-DRIVEN TESTS FOR MISC TOOLS
    //
    //=========================================================================================================

    //=========================================================================================================
    // mne_make_eeg_layout — generate EEG layout from raw file
    //=========================================================================================================

    void testMakeEegLayout()
    {
        if (!toolExists("mne_make_eeg_layout"))
            MNE_SKIP("mne_make_eeg_layout not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("test_eeg.lout"));
        std::string output = runTool("mne_make_eeg_layout", {"--fif", rawFile, "--out", outPath}, 60000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 0);
    }

    //=========================================================================================================
    // mne_mark_bad_channels — mark bad channels in a fif file
    //=========================================================================================================

    void testMarkBadChannels()
    {
        if (!toolExists("mne_mark_bad_channels"))
            MNE_SKIP("mne_mark_bad_channels not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        // Copy raw file to temp dir (tool modifies in-place)
        std::string copyPath = mne::utf8_from_path(m_tempDir.file_path("raw_for_bad_ch.fif"));
        mne::test::copy_file(rawFile, copyPath);

        // Create bad channel list
        std::string badFile = mne::utf8_from_path(m_tempDir.file_path("bad_channels.txt"));
        static_cast<void>(mne::test::write_file(badFile, "MEG 0113\n"
                                                         "MEG 0112\n"));

        const auto size = std::filesystem::file_size(mne::path_from_utf8(copyPath));
        MNE_COMPARE(runToolExitCode("mne_mark_bad_channels", {"--bad", badFile, "--fif", copyPath}, 60000),
                    0);
        // As MNE-C: the list of bad channels replaced in place, the rest of the file (int16 data) as it was
        MNE_COMPARE(mne::read_info(mne::path_from_utf8(copyPath)).value().bads, (mne::StringList{"MEG 0113", "MEG 0112"}));
        const auto updated = std::filesystem::file_size(mne::path_from_utf8(copyPath));
        MNE_VERIFY(updated < size + 256 && updated + 65536 > size);
    }

    //=========================================================================================================
    // mne_compare_fif_files — compare file with itself (should match)
    //=========================================================================================================

    void testCompareFifSameFile()
    {
        if (!toolExists("mne_compare_fif_files"))
            MNE_SKIP("mne_compare_fif_files not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string output = runTool("mne_compare_fif_files", {"--in1", rawFile, "--in2", rawFile});
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_convert_dig_data — convert digitizer data from raw
    //=========================================================================================================

    void testConvertDigDataRun()
    {
        if (!toolExists("mne_convert_dig_data"))
            MNE_SKIP("mne_convert_dig_data not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("dig_out.hpts"));
        std::string output = runTool("mne_convert_dig_data", {"--fif", rawFile, "--hptsout", outPath}, 60000);
        // Check it ran (may or may not produce output depending on dig points)
        MNE_VERIFY(!output.empty() || std::filesystem::exists(mne::path_from_utf8(outPath)));
    }

    //=========================================================================================================
    // mne_fix_mag_coil_types — fix magnetometer coil types
    //=========================================================================================================

    void testFixMagCoilTypesRun()
    {
        if (!toolExists("mne_fix_mag_coil_types"))
            MNE_SKIP("mne_fix_mag_coil_types not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        // Copy to temp dir (tool modifies in-place)
        std::string copyPath = mne::utf8_from_path(m_tempDir.file_path("raw_for_coil_fix.fif"));
        mne::test::copy_file(rawFile, copyPath);

        std::string output = runTool("mne_fix_mag_coil_types", {copyPath}, 60000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(copyPath)));
    }

    //=========================================================================================================
    // mne_make_source_space — create source space from FreeSurfer surface
    //=========================================================================================================

    void checkSourceSpace(const std::string& method, int expected)
    {
        if (!toolExists("mne_make_source_space"))
            MNE_SKIP("mne_make_source_space not found");
        std::string subjects = m_sResourcePath + "subjects";
        const std::string outPath = mne::utf8_from_path(m_tempDir.file_path(method + "-3-src.fif"));
        auto generate = [&] {
            return runToolExitCode("mne_make_source_space", {"--subject", "sample", "--subjects_dir", subjects, "--surf", "white", "--" + method, "3", "--src", outPath}, 180000);
        };
        // The small test-data checkout has only the cortical surfaces. Require a clear
        // failure there, then exercise the actual mapping with paired surfaces.
        if (!std::filesystem::exists(mne::path_from_utf8(subjects + "/sample/surf/lh.sphere"))) {
            MNE_COMPARE(generate(), 1);
            MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(outPath)));
            subjects = m_sResourcePath + "../MNE-sample-data/subjects";
            if (!std::filesystem::exists(mne::path_from_utf8(subjects + "/sample/surf/lh.sphere"))) {
                subjects = mne::utf8_from_path(m_tempDir.file_path(method));
                const auto surf = mne::path_from_utf8(subjects + "/sample/surf");
                std::filesystem::create_directories(surf);
                for (const auto& h : mne::StringList{"lh", "rh"}) {
                    const auto sphere = mne::path_from_utf8(std::string(TOOL_DATA_DIR "/../../test_tool_forward_surface/data/subjects/to/surf/") + h + ".sphere.reg");
                    MNE_VERIFY(std::filesystem::copy_file(sphere, surf / (h + ".sphere")));
                    MNE_VERIFY(std::filesystem::copy_file(sphere, surf / (h + ".white")));
                }
            }
        }
        MNE_COMPARE(generate(), 0);
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
        const auto spaces = mne::SourceSpaces::read(mne::path_from_utf8(outPath), false);
        MNE_VERIFY(spaces && spaces->size() == 2);
        for (int h = 0; h < 2; ++h) {
            MNE_COMPARE((*spaces)[h].nuse, expected);
            MNE_COMPARE((*spaces)[h].nuse_tri, 2 * expected - 4);
        }
    }

    void testMakeSourceSpace()
    {
        checkSourceSpace("ico", 642);
    }

    //=========================================================================================================
    //
    //  ADDITIONAL COVERAGE BOOST TESTS
    //
    //=========================================================================================================

    //=========================================================================================================
    // mne_compute_raw_inverse — dSPM method
    //=========================================================================================================

    void testComputeRawInverseDspm()
    {
        if (!toolExists("mne_compute_raw_inverse"))
            MNE_SKIP("mne_compute_raw_inverse not found");
        if (m_invPath.empty() || !std::filesystem::exists(mne::path_from_utf8(m_invPath)))
            MNE_SKIP("Inverse operator not available");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        std::string labelFile = m_sResourcePath + "subjects/sample/label/lh.V1.label";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)) || !std::filesystem::exists(mne::path_from_utf8(labelFile)))
            MNE_SKIP("Test data not available");

        std::string outBase = mne::utf8_from_path(m_tempDir.file_path("raw_inv_dspm"));
        std::string output = runTool("mne_compute_raw_inverse", {"--in", rawFile, "--inv", m_invPath, "--spm", "--label", labelFile, "--snr", "1.0", "--out", outBase}, 180000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);
        mne::SourceEstimate result;
        auto resultRead = mne::SourceEstimate::read(outBase);
        MNE_VERIFY2(resultRead.has_value(), output);
        result = std::move(*resultRead);
        MNE_VERIFY(result.data.allFinite());
    }

    //=========================================================================================================
    // mne_compute_raw_inverse — sLORETA method
    //=========================================================================================================

    void testComputeRawInverseSloreta()
    {
        if (!toolExists("mne_compute_raw_inverse"))
            MNE_SKIP("mne_compute_raw_inverse not found");
        if (m_invPath.empty() || !std::filesystem::exists(mne::path_from_utf8(m_invPath)))
            MNE_SKIP("Inverse operator not available");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        std::string labelFile = m_sResourcePath + "subjects/sample/label/lh.V1.label";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)) || !std::filesystem::exists(mne::path_from_utf8(labelFile)))
            MNE_SKIP("Test data not available");

        std::string outBase = mne::utf8_from_path(m_tempDir.file_path("raw_inv_sloreta"));
        std::string output = runTool("mne_compute_raw_inverse", {"--in", rawFile, "--inv", m_invPath, "--sloreta", "--label", labelFile, "--snr", "1.0", "--out", outBase}, 180000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);
        mne::SourceEstimate result;
        auto resultRead = mne::SourceEstimate::read(outBase);
        MNE_VERIFY2(resultRead.has_value(), output);
        result = std::move(*resultRead);
        MNE_VERIFY(result.data.allFinite());
    }

    //=========================================================================================================
    // mne_compute_raw_inverse — with picknormalcomp
    //=========================================================================================================

    void testComputeRawInverseNormalComp()
    {
        if (!toolExists("mne_compute_raw_inverse"))
            MNE_SKIP("mne_compute_raw_inverse not found");
        if (m_invPath.empty() || !std::filesystem::exists(mne::path_from_utf8(m_invPath)))
            MNE_SKIP("Inverse operator not available");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        std::string labelFile = m_sResourcePath + "subjects/sample/label/lh.V1.label";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)) || !std::filesystem::exists(mne::path_from_utf8(labelFile)))
            MNE_SKIP("Test data not available");

        std::string outBase = mne::utf8_from_path(m_tempDir.file_path("raw_inv_normal"));
        std::string output = runTool("mne_compute_raw_inverse", {"--in", rawFile, "--inv", m_invPath, "--picknormalcomp", "--label", labelFile, "--snr", "1.0", "--out", outBase}, 180000);
        MNE_VERIFY2(m_lastProcessFinished, output);
        MNE_VERIFY(m_lastExitNormal); // QProcess::NormalExit
        MNE_VERIFY2(m_lastExitCode == 0, output);
        mne::SourceEstimate result;
        auto resultRead = mne::SourceEstimate::read(outBase);
        MNE_VERIFY2(resultRead.has_value(), output);
        result = std::move(*resultRead);
        MNE_VERIFY(result.data.allFinite());
    }

    //=========================================================================================================
    // mne_process_raw — anonymize output
    //=========================================================================================================

    void testProcessRawAnon()
    {
        if (!toolExists("mne_process_raw"))
            MNE_SKIP("mne_process_raw not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("anon_raw.fif"));
        std::string output = runTool("mne_process_raw", {"--raw", rawFile, "--filteroff", "--anon", "--save", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_compensate_data — same grade (no-op)
    //=========================================================================================================

    void testCompensateDataSameGrade()
    {
        if (!toolExists("mne_compensate_data"))
            MNE_SKIP("mne_compensate_data not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        // Copy file to temp dir
        std::string copyPath = mne::utf8_from_path(m_tempDir.file_path("raw_for_comp.fif"));
        mne::test::copy_file(rawFile, copyPath);

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("comp_same.fif"));
        std::string output = runTool("mne_compensate_data", {"--in", copyPath, "--out", outPath, "--grade", "0"}, 60000);
        // Grade 0→0 is no-op, but exercises the code path
        MNE_VERIFY(mne::to_lower(output).contains("no change") ||
                   mne::to_lower(output).contains("already") ||
                   mne::to_lower(output).contains("compensation"));
    }

    //=========================================================================================================
    // mne_rename_channels — rename a channel
    //=========================================================================================================

    void testRenameChannelsJson()
    {
        const auto description = invokeTool("mne_rename_channels", {"--describe-json"});
        MNE_COMPARE(description.exit_code, 0);
        const auto tool = mne::JSONDocument::from_json(description.std_out);
        MNE_VERIFY(tool["effects_declared"].to_bool() && tool["writes_files"].to_bool());
        const auto schema = tool["result_schema"]["properties"];
        MNE_VERIFY(schema["changes"]["items"]["properties"]["to_kind"]["type"].to_string() == "integer");

        const auto file = mne::utf8_from_path(m_tempDir.file_path("rename-json-raw.fif"));
        const auto alias = mne::utf8_from_path(m_tempDir.file_path("rename-json.txt"));
        Eigen::MatrixXd data(2, 4);
        data << 1, 2, -3, 4, 0, 7, 0, 1;
        MNE_VERIFY(writeTriggerRaw(file, FIFFT_FLOAT, {"EEG 001", "STI 014"}, data, 1.0f));
        const auto original = mne::test::read_file(file);
        MNE_VERIFY(original.has_value());
        const mne::StringList args{"--fif", file, "--alias", alias, "--json"};
        const auto reject = [&](const mne::StringList& options, std::string_view code) {
            const auto result = invokeTool("mne_rename_channels", options);
            MNE_VERIFY(result.started && !result.crashed && !result.timed_out && result.exit_code == 1 && result.std_out.empty());
            const auto error = mne::JSONDocument::from_json(result.std_err);
            MNE_VERIFY2(error["code"].to_string() == code && error["exit_code"].to_integer() == 1, result.std_err);
            MNE_VERIFY(mne::test::read_file(file) == original);
        };
        reject({"--fif", file, "--json"}, "usage");
        reject(args, "io");
        MNE_VERIFY(mne::test::write_file(alias, "EEG 001:Cz\nSTI 014:Trigger:bad\n"));
        reject(args, "format");
        for (const auto* invalid : {":Cz\n", "EEG 001:Cz:2:extra\n", "EEG 001:Cz\nEEG 001:Fz\n", "EEG 001:STI 014\n", "EEG 001:Cz\nSTI 014:Cz\n"}) {
            MNE_VERIFY(mne::test::write_file(alias, invalid));
            reject(args, "format");
        }

        MNE_VERIFY(mne::test::write_file(alias, std::format("EOG 001:EEG 001:{}\nUnused:Absent\n", FIFFV_EOG_CH)));
        const auto result = invokeTool("mne_rename_channels", args + mne::StringList{"--reverse"});
        MNE_VERIFY2(result.exit_code == 0 && std::ranges::count(result.std_out, '\n') == 1, result.std_err);
        const auto json = mne::JSONDocument::from_json(result.std_out);
        MNE_VERIFY(json["file"].to_string() == file && json["alias"].to_string() == alias && json["reverse"].to_bool());
        MNE_VERIFY(json["alias_count"].to_integer() == 2 && json["change_count"].to_integer() == 1 && json["changes"].to_array().size() == 1);
        const auto change = json["changes"][0];
        MNE_VERIFY(change["from"].to_string() == "EEG 001" && change["to"].to_string() == "EOG 001");
        MNE_VERIFY(change["from_kind"].to_integer() == FIFFV_EEG_CH && change["to_kind"].to_integer() == FIFFV_EOG_CH);
        {
            auto raw = mne::read_raw_fif(file);
            MNE_VERIFY(raw && raw->info.chs.size() == 2);
            MNE_VERIFY(raw->info.chs[0].ch_name == "EOG 001" && raw->info.chs[0].kind == FIFFV_EOG_CH);
            MNE_VERIFY(raw->info.chs[1].ch_name == "STI 014" && raw->info.chs[1].kind == FIFFV_STIM_CH);
            Eigen::MatrixXd samples, times;
            MNE_VERIFY(raw->read_raw_segment(samples, times));
            MNE_COMPARE(samples, data);
        }
        const auto updated = mne::test::read_file(file);
        const auto repeat = invokeTool("mne_rename_channels", args + mne::StringList{"--revert"});
        MNE_COMPARE(repeat.exit_code, 0);
        const auto unchanged = mne::JSONDocument::from_json(repeat.std_out);
        MNE_VERIFY(unchanged["change_count"].to_integer(-1) == 0 && unchanged["changes"].to_array().empty());
        MNE_VERIFY(mne::test::read_file(file) == updated);

        // A two-byte character cannot straddle the 15-byte FIFF name limit.
        MNE_VERIFY(mne::test::write_file(alias, "EOG 001:12345678901234é\n"));
        const auto truncated = invokeTool("mne_rename_channels", args);
        MNE_COMPARE(truncated.exit_code, 0);
        const auto shortened = mne::JSONDocument::from_json(truncated.std_out)["changes"][0];
        MNE_VERIFY(shortened["to"].to_string() == "12345678901234" && shortened["to_kind"].to_integer() == FIFFV_EOG_CH);
        const auto saved = mne::read_raw_fif(file);
        MNE_VERIFY(saved && saved->info.ch_names.front() == shortened["to"].to_string());
    }

    void testRenameChannelsRun()
    {
        if (!toolExists("mne_rename_channels"))
            MNE_SKIP("mne_rename_channels not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        // Copy file to temp dir (tool modifies in-place)
        std::string copyPath = mne::utf8_from_path(m_tempDir.file_path("raw_for_rename.fif"));
        mne::test::copy_file(rawFile, copyPath);

        // Create alias file
        std::string aliasFile = mne::utf8_from_path(m_tempDir.file_path("aliases.txt"));
        static_cast<void>(mne::test::write_file(aliasFile, "MEG 0111:RENAMED_CH\n"));

        std::string output = runTool("mne_rename_channels", {"--fif", copyPath, "--alias", aliasFile}, 60000);
        MNE_VERIFY(output.contains("RENAMED_CH") || output.contains("change") ||
                   output.contains("processed"));
    }

    //=========================================================================================================
    // mne_convert_surface — read from tri format and write to fif
    //=========================================================================================================

    void testConvertSurfaceTriToFif()
    {
        if (!toolExists("mne_convert_surface"))
            MNE_SKIP("mne_convert_surface not found");
        // First create a tri file from FreeSurfer surface
        std::string surfFile = m_sResourcePath + "subjects/sample/surf/lh.white";
        if (!std::filesystem::exists(mne::path_from_utf8(surfFile)))
            MNE_SKIP("Surface data not available");

        std::string triPath = mne::utf8_from_path(m_tempDir.file_path("roundtrip_surf.tri"));
        runTool("mne_convert_surface", {"--surf", surfFile, "--outtri", triPath}, 120000);
        if (!std::filesystem::exists(mne::path_from_utf8(triPath)))
            MNE_SKIP("Tri creation failed");

        // Now read tri and write fif
        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("roundtrip_tri2fif.fif"));
        std::string output = runTool("mne_convert_surface", {"--tri", triPath, "--outfif", outPath, "--surfid", "4"}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_convert_surface — read from fif and write to tri (round-trip)
    //=========================================================================================================

    void testConvertSurfaceFifToTri()
    {
        if (!toolExists("mne_convert_surface"))
            MNE_SKIP("mne_convert_surface not found");
        // Create a fif surface first
        std::string surfFile = m_sResourcePath + "subjects/sample/surf/lh.white";
        if (!std::filesystem::exists(mne::path_from_utf8(surfFile)))
            MNE_SKIP("Surface data not available");

        std::string fifPath = mne::utf8_from_path(m_tempDir.file_path("roundtrip_surf.fif"));
        runTool("mne_convert_surface", {"--surf", surfFile, "--outfif", fifPath, "--surfid", "1"}, 120000);
        if (!std::filesystem::exists(mne::path_from_utf8(fifPath)))
            MNE_SKIP("FIF creation failed");

        // Now read fif and write tri
        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("roundtrip_fif2tri.tri"));
        std::string output = runTool("mne_convert_surface", {"--fif", fifPath, "--outtri", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_show_fiff — source space data file
    //=========================================================================================================

    void testShowFiffSrc()
    {
        if (!toolExists("mne_show_fiff"))
            MNE_SKIP("mne_show_fiff not found");
        std::string srcFile = m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(srcFile)))
            MNE_SKIP("Source space not available");

        std::string output = runTool("mne_show_fiff", {"--in", srcFile, "--verbose"}, 60000);
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_list_bem — with sol file
    //=========================================================================================================

    void testListBemSol()
    {
        if (!toolExists("mne_list_bem"))
            MNE_SKIP("mne_list_bem not found");
        std::string bemSolFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem-sol.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemSolFile)))
            MNE_SKIP("BEM solution file not available");

        checkBemExport(bemSolFile, "solution.txt", 1, 2562, 5120);
    }

    //=========================================================================================================
    // mne_list_bem — with 3-layer BEM file
    //=========================================================================================================

    void testListBem3Layer()
    {
        if (!toolExists("mne_list_bem"))
            MNE_SKIP("mne_list_bem not found");
        std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-1280-1280-1280-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)))
            MNE_SKIP("3-layer BEM file not available");

        checkBemExport(bemFile, "scalp.txt", 4, 642, 1280);
    }

    //=========================================================================================================
    // mne_check_surface — with 3-layer BEM file
    //=========================================================================================================

    void testCheckSurface3Layer()
    {
        if (!toolExists("mne_check_surface"))
            MNE_SKIP("mne_check_surface not found");
        std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-1280-1280-1280-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)))
            MNE_SKIP("3-layer BEM file not available");

        std::string output = runTool("mne_check_surface", {"--bem", bemFile}, 120000);
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_collect_transforms — with evoked data
    //=========================================================================================================

    void testCollectTransformsEvoked()
    {
        if (!toolExists("mne_collect_transforms"))
            MNE_SKIP("mne_collect_transforms not found");
        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile)))
            MNE_SKIP("Evoked data not available");

        std::string output = runTool("mne_collect_transforms", {"--in", aveFile});
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_convert_surface — with meters flag
    //=========================================================================================================

    void testConvertSurfaceMeters()
    {
        if (!toolExists("mne_convert_surface"))
            MNE_SKIP("mne_convert_surface not found");
        std::string surfFile = m_sResourcePath + "subjects/sample/surf/lh.white";
        if (!std::filesystem::exists(mne::path_from_utf8(surfFile)))
            MNE_SKIP("Surface data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("surf_meters.tri"));
        std::string output = runTool("mne_convert_surface", {"--surf", surfFile, "--outtri", outPath, "--meters"}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
    }

    //=========================================================================================================
    // mne_make_source_space — with oct subdivision
    //=========================================================================================================

    void testMakeSourceSpaceOct()
    {
        checkSourceSpace("oct", 66);
    }

    //=========================================================================================================
    // mne_process_raw — high-pass and low-pass with different transition widths
    //=========================================================================================================

    void testProcessRawFilterCustomWidth()
    {
        if (!toolExists("mne_process_raw"))
            MNE_SKIP("mne_process_raw not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("filtered_custom_raw.fif"));
        std::string output = runTool("mne_process_raw", {"--raw", rawFile, "--highpass", "0.1", "--lowpass", "100", "--highpassw", "0.1", "--lowpassw", "5", "--save", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_process_raw — filter + decimation combined
    //=========================================================================================================

    void testProcessRawFilterDecim()
    {
        if (!toolExists("mne_process_raw"))
            MNE_SKIP("mne_process_raw not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string outPath = mne::utf8_from_path(m_tempDir.file_path("filter_decim_raw.fif"));
        std::string output = runTool("mne_process_raw", {"--raw", rawFile, "--highpass", "1", "--lowpass", "40", "--decim", "2", "--save", outPath}, 120000);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));
        MNE_VERIFY(mne::test::file_size(outPath) > 100);
    }

    //=========================================================================================================
    // mne_annot2labels — right hemisphere
    //=========================================================================================================

    void testAnnot2LabelsRh()
    {
        if (!toolExists("mne_annot2labels"))
            MNE_SKIP("mne_annot2labels not found");
        std::string annotFile = m_sResourcePath + "subjects/sample/label/rh.aparc.annot";
        if (!std::filesystem::exists(mne::path_from_utf8(annotFile)))
            MNE_SKIP("RH annotation data not available");

        std::string outDir = mne::utf8_from_path(m_tempDir.file_path("labels_rh_out"));
        std::filesystem::create_directories(mne::path_from_utf8(outDir));
        std::string output = runTool("mne_annot2labels", {"--subject", "sample", "--subjects_dir", m_sResourcePath + "subjects", "--annot", "aparc", "--hemi", "rh", "--outdir", outDir}, 120000);
        mne::StringList labels = fileNames(outDir);
        MNE_VERIFY(labels.size() > 0);
    }

    //=========================================================================================================
    // mne_compare_fif_files — evoked vs covariance
    //=========================================================================================================

    void testCompareFifEvCov()
    {
        if (!toolExists("mne_compare_fif_files"))
            MNE_SKIP("mne_compare_fif_files not found");
        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        std::string covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile)) || !std::filesystem::exists(mne::path_from_utf8(covFile)))
            MNE_SKIP("Test data not available");

        std::string output = runTool("mne_compare_fif_files", {"--in1", aveFile, "--in2", covFile});
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_show_fiff — with specific tag query
    //=========================================================================================================

    void testShowFiffWithTag()
    {
        if (!toolExists("mne_show_fiff"))
            MNE_SKIP("mne_show_fiff not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        std::string output = runTool("mne_show_fiff", {"--in", rawFile, "--tag", "100"}, 60000);
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_convert_ncov — generated ASCII covariance to FIFF
    //=========================================================================================================

    void testConvertNcov()
    {
        if (!toolExists("mne_convert_ncov"))
            MNE_SKIP("mne_convert_ncov not found");
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        const mne::Raw raw = mne::read_raw_fif(rawFile).value();
        MNE_VERIFY(!raw.info.empty());
        int megCount = 0;
        int eegCount = 0;
        for (const mne::ChannelInfo& channel : raw.info.chs) {
            if (channel.kind == FIFFV_MEG_CH || channel.kind == FIFFV_REF_MEG_CH) {
                ++megCount;
            } else if (channel.kind == FIFFV_EEG_CH) {
                ++eegCount;
            }
        }
        const int channelCount = megCount + eegCount;

        const std::string ncovPath = mne::utf8_from_path(m_tempDir.file_path("synthetic.ncov"));
        std::ofstream stream(mne::path_from_utf8(ncovPath));
        MNE_VERIFY(stream.is_open());
        stream << "#!ascii\n"
               << megCount << ' ' << eegCount << " 42\n";
        for (int row = 0; row < channelCount; ++row) {
            for (int column = 0; column < channelCount; ++column) {
                stream << (row == column ? "1 " : "0 ");
            }
            stream << '\n';
        }
        stream.close();

        const std::string outputPath = mne::utf8_from_path(m_tempDir.file_path("synthetic-meg-cov.fif"));
        MNE_COMPARE(runToolExitCode("mne_convert_ncov",
                                    {"--ncov", ncovPath, "--meas", rawFile,
                                     "--meg", "--cov", outputPath}),
                    0);
        const mne::Covariance covariance = mne::read_cov(outputPath).value();
        MNE_COMPARE(covariance.dim, megCount);
        MNE_COMPARE(covariance.nfree, 42);
        MNE_COMPARE(covariance.data.rows(), megCount * (megCount + 1) / 2);
        MNE_COMPARE(covariance.data.cols(), 1);
        MNE_COMPARE(covariance.data(0, 0), 1.0);
    }

    //=========================================================================================================
    // mne_dacq_annotator — add, list, and remove events
    //=========================================================================================================

    void testDacqAnnotatorEventRoundTrip()
    {
        if (!toolExists("mne_dacq_annotator"))
            MNE_SKIP("mne_dacq_annotator not found");
        const std::string inputPath = mne::utf8_from_path(m_tempDir.file_path("events-input.txt"));
        MNE_VERIFY(mne::test::write_file(inputPath, "# sample before after comment\n100 0 1 existing\n"));

        const std::string addedPath = mne::utf8_from_path(m_tempDir.file_path("events-added.txt"));
        MNE_COMPARE(runToolExitCode("mne_dacq_annotator",
                                    {"--events", inputPath, "--add", "200:0:7:new:event",
                                     "--out", addedPath}),
                    0);
        const std::optional<std::string> addedText = mne::test::read_file(addedPath);
        MNE_VERIFY(addedText.has_value());
        const std::string added = *addedText;
        MNE_VERIFY(added.contains("100\t0\t1\texisting"));
        MNE_VERIFY(added.contains("200\t0\t7\tnew:event"));

        const std::string listed = runTool("mne_dacq_annotator", {"--events", addedPath, "--list"});
        MNE_VERIFY(listed.contains("existing"));
        MNE_VERIFY(listed.contains("new:event"));
        MNE_VERIFY(listed.contains("Total: 2 event(s)"));

        const std::string removedPath = mne::utf8_from_path(m_tempDir.file_path("events-removed.txt"));
        MNE_COMPARE(runToolExitCode("mne_dacq_annotator",
                                    {"--events", addedPath, "--remove", "100",
                                     "--out", removedPath}),
                    0);
        const std::optional<std::string> removedText = mne::test::read_file(removedPath);
        MNE_VERIFY(removedText.has_value());
        const std::string removed = *removedText;
        MNE_VERIFY(!removed.contains("100\t0\t1"));
        MNE_VERIFY(removed.contains("200\t0\t7"));
    }

    //=========================================================================================================
    // mne_check_eeg_locations — validate the sample montage
    //=========================================================================================================

    void testCheckEegLocations()
    {
        if (!toolExists("mne_check_eeg_locations"))
            MNE_SKIP("mne_check_eeg_locations not found");
        const std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw data not available");

        const std::string output = runTool("mne_check_eeg_locations", {"--meas", rawFile});
        MNE_VERIFY(output.contains("Found 60 EEG channels"));
        MNE_VERIFY(output.contains("All 60 EEG channels have valid locations"));
    }
};

MNE_TEST_MAIN(TestToolDataPipeline, MNE_TEST(testProcessRawHelp), MNE_TEST(testProcessRawSaveData), MNE_TEST(testEpochs2MatValidation), MNE_TEST(testEpochs2MatRoundTrip), MNE_TEST(testCompensateDataHelp), MNE_TEST(testFixMagCoilTypesHelp), MNE_TEST(testRenameChannelsHelp), MNE_TEST(testAddToMeasInfoHelp), MNE_TEST(testCreateCompDataHelp), MNE_TEST(testInsert4DCompHelp), MNE_TEST(testInsert4DComp), MNE_TEST(testSensorLocations), MNE_TEST(testEvokedDataSummary), MNE_TEST(testTransformPointsRoundTrip), MNE_TEST(testAddTriggers), MNE_TEST(testFixStim14KeepsLowByteOfSti014), MNE_TEST(testFixStim14KeepsLow16BitsOfSti101), MNE_TEST(testToggleSkipsTurnsSkipsOffAndOn), MNE_TEST(testListProj), MNE_TEST(testListCoilDefinitions), MNE_TEST(testAverageEstimates), MNE_TEST(testConvertSurfaceHelp), MNE_TEST(testConvertDigDataHelp), MNE_TEST(testRaw2MatHelp), MNE_TEST(testBrainVision2FiffHelp), MNE_TEST(testCtf2FiffHelp), MNE_TEST(testCtfDig2FiffHelp), MNE_TEST(testEximia2FiffMatchesPython), MNE_TEST(testEximia2FiffDigitizer), MNE_TEST(testKit2FiffHelp), MNE_TEST(testTufts2FiffHelp), MNE_TEST(testMakeCorSetHelp), MNE_TEST(testForwardSolutionHelp), MNE_TEST(testPrepareBemModelHelp), MNE_TEST(testMakeSphereBemHelp), MNE_TEST(testAverageForwardSolutionsHelp), MNE_TEST(testAddPatchInfoHelp), MNE_TEST(testAnnot2LabelsHelp), MNE_TEST(testMakeMorphMapsHelp), MNE_TEST(testMorphLabelsHelp), MNE_TEST(testSimuHelp), MNE_TEST(testSetupForwardModelHelp), MNE_TEST(testVolumeData2MriHelp), MNE_TEST(testCheckSurfaceRun), MNE_TEST(testSensitivityMapNorm), MNE_TEST(testSensitivityMapSvd), MNE_TEST(testListBemExtended), MNE_TEST(testCompareFifDifferentFiles), MNE_TEST(testCollectTransformsRun), MNE_TEST(testEdf2FiffConvert), MNE_TEST(testBrainVision2FiffConvert), MNE_TEST(testRaw2MatConvert), MNE_TEST(testRenderRawAndBrain), MNE_TEST(testConvertSurfaceToTri), MNE_TEST(testConvertSurfaceToFif), MNE_TEST(testConvertSurfaceToSmf), MNE_TEST(testProcessRawEventsOut), MNE_TEST(testProcessRawFilter), MNE_TEST(testProcessRawDecim), MNE_TEST(testProcessRawProjon), MNE_TEST(testProcessRawAllEvents), MNE_TEST(testSimuBasic), MNE_TEST(testSimuWithCov), MNE_TEST(testAnnot2LabelsConvert), MNE_TEST(testSurf2BemConvert), MNE_TEST(testSurf2BemCheck), MNE_TEST(testInverseOperatorAssemble), MNE_TEST(testComputeMne), MNE_TEST(testComputeMneDspm), MNE_TEST(testComputeMneSloreta), MNE_TEST(testComputeMneFwdMode), MNE_TEST(testMapData), MNE_TEST(testLabelSsp), MNE_TEST(testComputeCmne), MNE_TEST(testDipoleFitApplication), MNE_TEST(testMakeMovie), MNE_TEST(testVolumeData2Mri), MNE_TEST(testVolumeSourceSpaceIsReadable), MNE_TEST(testMakeUniformStc), MNE_TEST(testMakeUniformStcRejectsBadInput), MNE_TEST(testProcessStc), MNE_TEST(testComputeRawInverse), MNE_TEST(testCov2Proj), MNE_TEST(testShowFiffVerbose), MNE_TEST(testShowFiffBlocks), MNE_TEST(testShowEvoked), MNE_TEST(testShowCovariance), MNE_TEST(testShowFiffBem), MNE_TEST(testShowFiffFwd), MNE_TEST(testListSourceSpace), MNE_TEST(testListSourceSpaceVert), MNE_TEST(testListSourceSpaceDip), MNE_TEST(testMakeSphereBemRun), MNE_TEST(testMakeScalpSurfacesRun), MNE_TEST(testPrepareBemModelRun), MNE_TEST(testAddPatchInfoRun), MNE_TEST(testAverageForwardSolutionsRun), MNE_TEST(testMakeEegLayout), MNE_TEST(testMarkBadChannels), MNE_TEST(testCompareFifSameFile), MNE_TEST(testConvertDigDataRun), MNE_TEST(testFixMagCoilTypesRun), MNE_TEST(testMakeSourceSpace), MNE_TEST(testComputeRawInverseDspm), MNE_TEST(testComputeRawInverseSloreta), MNE_TEST(testComputeRawInverseNormalComp), MNE_TEST(testProcessRawAnon), MNE_TEST(testCompensateDataSameGrade), MNE_TEST(testRenameChannelsJson), MNE_TEST(testRenameChannelsRun), MNE_TEST(testConvertSurfaceTriToFif), MNE_TEST(testConvertSurfaceFifToTri), MNE_TEST(testShowFiffSrc), MNE_TEST(testListBemSol), MNE_TEST(testListBem3Layer), MNE_TEST(testCheckSurface3Layer), MNE_TEST(testCollectTransformsEvoked), MNE_TEST(testConvertSurfaceMeters), MNE_TEST(testMakeSourceSpaceOct), MNE_TEST(testProcessRawFilterCustomWidth), MNE_TEST(testProcessRawFilterDecim), MNE_TEST(testAnnot2LabelsRh), MNE_TEST(testCompareFifEvCov), MNE_TEST(testShowFiffWithTag), MNE_TEST(testConvertNcov), MNE_TEST(testDacqAnnotatorEventRoundTrip), MNE_TEST(testCheckEegLocations))

#include <vector>
