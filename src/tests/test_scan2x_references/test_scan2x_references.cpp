//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan2x_references.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Checks the committed reference outputs of the MNE Scan 2.x plugins and the helper that compares with them.
 *
 * The references in src/tests/test_scan2x_references/data outlive the 2.x plugins: this test needs neither the plugins nor
 * external data. It loads every manifest, checks that every array and FIFF file it names is there and readable, that
 * the whole set stays small, and that scan2x::matches() and scan2x::compare_references() decide as documented.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/scan2x_reference.h"
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <string>
#include <vector>
#include <format>

//=============================================================================================================

class TestScan2xReferences
{
public:
    void initTestCase();
    void listsEveryPlugin();
    void loadsEveryManifest_data();
    void loadsEveryManifest();
    void readsTheFiffFiles();
    void matchesItself();
    void staysSmall();
    void comparesWithinTolerance();
    void scalesByRow();
    void skipsValuesThatAreNotCompared();
    void roundTripsArrays();
    void reportsChangedReferences();

private:
    std::vector<std::string> m_plugins; /**< The plugins of index.json. */
};

//=============================================================================================================

void TestScan2xReferences::initTestCase()
{
    std::string error;
    m_plugins = scan2x::reference_plugins(scan2x::reference_root(), error);
    MNE_VERIFY2(error.empty(), error.c_str());
}

//=============================================================================================================

void TestScan2xReferences::listsEveryPlugin()
{
    // The 2.x processing plugins and the engine nodes that replace them (D39)
    const std::map<std::string, std::string> nodes{{"averaging", "EvokedStream"},
                                                   {"covariance", "CovarianceStream"},
                                                   {"hpi", "HeadPositionStream"},
                                                   {"noisereduction", "NoiseReductionStream"},
                                                   {"rtfwd", "ForwardStream"},
                                                   {"rtclustmne", "SourceEstimateStream"},
                                                   {"neuronalconnectivity", "ConnectivityStream"},
                                                   {"writetofile", "RecordingOutput"}};
    MNE_COMPARE(m_plugins.size(), nodes.size());
    for (const std::string& plugin : m_plugins) {
        std::string error;
        const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / plugin, error);
        MNE_VERIFY2(reference, error.c_str());
        MNE_VERIFY2(nodes.contains(plugin), plugin.c_str());
        MNE_COMPARE(reference->manifest()["engine_node"].to_std_string(), nodes.at(plugin));
        MNE_COMPARE(reference->manifest()["plugin"].to_std_string(), plugin);
    }
}

//=============================================================================================================

void TestScan2xReferences::loadsEveryManifest_data()
{
    mne::test::add_column<std::string>("plugin");
    for (const std::string& plugin : m_plugins) {
        mne::test::new_row(plugin.c_str()) << plugin;
    }
}

void TestScan2xReferences::loadsEveryManifest()
{
    MNE_FETCH(std::string, plugin);
    std::string error;
    const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / plugin, error);
    MNE_VERIFY2(reference, error.c_str());
    const std::string problems = reference->check();
    MNE_VERIFY2(problems.empty(), problems.c_str());
    MNE_VERIFY(!reference->manifest()["notes"].to_array().empty());
    // Every capture has an entry for the plugin's settings and states what it produced
    for (const mne::JSONValue& run : reference->manifest()["captures"].to_array()) {
        MNE_VERIFY(!run["settings"].to_object().empty());
        MNE_VERIFY(!run["results"].to_object().empty());
    }
}

//=============================================================================================================

void TestScan2xReferences::readsTheFiffFiles()
{
    int files = 0;
    for (const std::string& plugin : m_plugins) {
        std::string error;
        const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / plugin, error);
        MNE_VERIFY2(reference, error.c_str());
        for (const std::string& name : reference->names("files")) {
            const std::string kind = reference->manifest()["files"][name]["kind"].to_std_string();
            if (kind == "evoked") {
                const auto evoked = reference->evoked_set(name, error);
                MNE_VERIFY2(evoked, error.c_str());
                MNE_VERIFY(!evoked->evoked.empty());
                // The averages of the last emission, with the number of epochs the capture recorded
                const std::string id = name.substr(0, name.find('/'));
                const mne::JSONValue& nave = reference->capture(id)["results"]["nave"];
                for (const mne::Evoked& average : evoked->evoked) {
                    MNE_VERIFY(average.data.allFinite());
                    MNE_COMPARE(average.nave, nave[average.comment].to_int(-1));
                }
            } else {
                MNE_COMPARE(kind, std::string("covariance"));
                const auto cov = reference->covariance(name, error);
                MNE_VERIFY2(cov, error.c_str());
                MNE_COMPARE(static_cast<std::size_t>(cov->data.rows()), cov->names.size());
                MNE_VERIFY(cov->data.isApprox(cov->data.transpose()));
                MNE_VERIFY(cov->data.diagonal().minCoeff() >= 0.0);
            }
            ++files;
        }
    }
    MNE_VERIFY(files > 0);
}

//=============================================================================================================

void TestScan2xReferences::matchesItself()
{
    for (const std::string& plugin : m_plugins) {
        std::string error;
        const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / plugin, error);
        MNE_VERIFY2(reference, error.c_str());
        const std::string differences = scan2x::compare_references(*reference, *reference);
        MNE_VERIFY2(differences.empty(), differences.c_str());
    }
}

//=============================================================================================================

void TestScan2xReferences::staysSmall()
{
    std::uintmax_t bytes = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(scan2x::reference_root())) {
        bytes += entry.is_regular_file() ? entry.file_size() : 0;
    }
    // The references are committed: 2 MB is the target, 5 MB the limit
    MNE_VERIFY2(bytes < 5u * 1024u * 1024u, std::format("{} bytes", bytes));
}

//=============================================================================================================

void TestScan2xReferences::comparesWithinTolerance()
{
    const Eigen::MatrixXd expected = (Eigen::MatrixXd(2, 2) << 1.0, -2.0, 0.5, 4.0).finished();
    const scan2x::Tolerance tolerance{.abs = 0.0, .rel = 1e-6, .compared = true, .per_row = false, .reason = "test"};
    std::string message;
    MNE_VERIFY(scan2x::matches(expected, expected, tolerance, message));

    // The bound scales with the largest reference magnitude (4): 4e-6
    Eigen::MatrixXd actual = expected;
    actual(1, 0) += 3e-6;
    MNE_VERIFY(scan2x::matches(actual, expected, tolerance, message));
    actual(1, 0) += 2e-6;
    MNE_VERIFY(!scan2x::matches(actual, expected, tolerance, message));
    MNE_VERIFY2(message.find("(1, 0)") != std::string::npos, message.c_str());

    // An absolute part covers values near zero
    const scan2x::Tolerance absolute{.abs = 1e-3, .rel = 0.0, .compared = true, .per_row = false, .reason = "test"};
    MNE_VERIFY(scan2x::matches(Eigen::MatrixXd::Constant(2, 2, 5e-4), Eigen::MatrixXd::Zero(2, 2), absolute, message));
    MNE_VERIFY(!scan2x::matches(Eigen::MatrixXd::Constant(2, 2, 2e-3), Eigen::MatrixXd::Zero(2, 2), absolute, message));

    // Another shape or values that are not finite never match
    MNE_VERIFY(!scan2x::matches(Eigen::MatrixXd::Zero(2, 3), expected, tolerance, message));
    MNE_VERIFY2(message.find("shape") != std::string::npos, message.c_str());
    actual = expected;
    actual(0, 0) = std::numeric_limits<double>::quiet_NaN();
    MNE_VERIFY(!scan2x::matches(actual, expected, tolerance, message));
}

//=============================================================================================================

void TestScan2xReferences::scalesByRow()
{
    // Gradiometer (T/m) and EEG (V) rows: scaled together, the EEG magnitude would hide a 1 % error of the gradiometer
    const Eigen::MatrixXd expected = (Eigen::MatrixXd(2, 2) << 1e-12, 2e-12, 1e-5, 2e-5).finished();
    Eigen::MatrixXd actual = expected;
    actual(0, 1) *= 1.01;
    std::string message;
    MNE_VERIFY(scan2x::matches(actual, expected, {.abs = 0.0, .rel = 1e-6, .compared = true, .per_row = false, .reason = "all"}, message));
    MNE_VERIFY(!scan2x::matches(actual, expected, {.abs = 0.0, .rel = 1e-6, .compared = true, .per_row = true, .reason = "row"}, message));
    MNE_VERIFY2(message.find("(0, 1)") != std::string::npos, message.c_str());
    actual(0, 1) = expected(0, 1) * (1.0 + 1e-7);
    MNE_VERIFY(scan2x::matches(actual, expected, {.abs = 0.0, .rel = 1e-6, .compared = true, .per_row = true, .reason = "row"}, message));
}

//=============================================================================================================

void TestScan2xReferences::skipsValuesThatAreNotCompared()
{
    // A non-deterministic 2.x output only fixes the shape
    const scan2x::Tolerance shapeOnly{.abs = 0.0, .rel = 0.0, .compared = false, .per_row = false, .reason = "random"};
    std::string message;
    MNE_VERIFY(scan2x::matches(Eigen::MatrixXd::Random(3, 4), Eigen::MatrixXd::Random(3, 4), shapeOnly, message));
    MNE_VERIFY(!scan2x::matches(Eigen::MatrixXd::Random(4, 3), Eigen::MatrixXd::Random(3, 4), shapeOnly, message));
}

//=============================================================================================================

void TestScan2xReferences::roundTripsArrays()
{
    mne::TemporaryDirectory directory;
    MNE_VERIFY(directory.is_valid());
    const std::filesystem::path file = directory.file_path("values.f64");
    const Eigen::MatrixXd values = (Eigen::MatrixXd(2, 3) << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0).finished();
    MNE_VERIFY(scan2x::write_array(file, values));
    MNE_COMPARE(std::filesystem::file_size(file), static_cast<std::uintmax_t>(6 * sizeof(double)));
    std::string error;
    const auto read = scan2x::read_array(file, 2, 3, error);
    MNE_VERIFY2(read, error.c_str());
    MNE_COMPARE(*read, values);
    // Column-major: the second value in the file is the first of the second row
    MNE_COMPARE((*scan2x::read_array(file, 6, 1, error))(1, 0), 4.0);
    MNE_VERIFY(!scan2x::read_array(file, 3, 3, error));
    MNE_VERIFY(error.find("3x3") != std::string::npos);
    MNE_VERIFY(!scan2x::read_array(directory.file_path("missing.f64"), 1, 1, error));
}

//=============================================================================================================

void TestScan2xReferences::reportsChangedReferences()
{
    // A copy of a reference whose array and results changed is reported with both differences
    MNE_VERIFY(!m_plugins.empty());
    mne::TemporaryDirectory directory;
    MNE_VERIFY(directory.is_valid());
    const std::filesystem::path copy = std::filesystem::path(directory.path()) / "covariance";
    std::filesystem::copy(scan2x::reference_root() / "covariance", copy, std::filesystem::copy_options::recursive);
    std::string error;
    const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / "covariance", error);
    MNE_VERIFY2(reference, error.c_str());

    const std::string name = reference->names("arrays").front();
    Eigen::MatrixXd changed = *reference->array(name, error);
    changed(0, 0) *= 1.001;
    MNE_VERIFY(scan2x::write_array(copy / reference->manifest()["arrays"][name]["file"].to_std_string(), changed));
    std::string manifest = *scan2x::read_text(copy / "manifest.json");
    const std::string emissions = "\"emissions\": ";
    const auto at = manifest.find(emissions);
    MNE_VERIFY(at != std::string::npos);
    manifest.insert(at + emissions.size(), "1");
    std::ofstream(copy / "manifest.json", std::ios::trunc) << manifest;

    const auto fresh = scan2x::ScanPluginReference::load(copy, error);
    MNE_VERIFY2(fresh, error.c_str());
    const std::string differences = scan2x::compare_references(*fresh, *reference);
    MNE_VERIFY2(differences.find(name) != std::string::npos, differences.c_str());
    MNE_VERIFY2(differences.find("results of capture default differ") != std::string::npos, differences.c_str());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestScan2xReferences, MNE_TEST(listsEveryPlugin), MNE_TEST_DATA(loadsEveryManifest), MNE_TEST(readsTheFiffFiles), MNE_TEST(matchesItself), MNE_TEST(staysSmall), MNE_TEST(comparesWithinTolerance), MNE_TEST(scalesByRow), MNE_TEST(skipsValuesThatAreNotCompared), MNE_TEST(roundTripsArrays), MNE_TEST(reportsChangedReferences))
