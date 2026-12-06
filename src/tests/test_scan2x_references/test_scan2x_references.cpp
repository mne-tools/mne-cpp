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

#include "../common/scan2x_reference.h"

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QTemporaryDir>
#include <QtTest>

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

//=============================================================================================================

class TestScan2xReferences : public QObject
{
    Q_OBJECT

private slots:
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
    QVERIFY2(error.empty(), error.c_str());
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
    QCOMPARE(m_plugins.size(), nodes.size());
    for (const std::string& plugin : m_plugins) {
        std::string error;
        const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / plugin, error);
        QVERIFY2(reference, error.c_str());
        QVERIFY2(nodes.contains(plugin), plugin.c_str());
        QCOMPARE(reference->manifest()["engine_node"].to_std_string(), nodes.at(plugin));
        QCOMPARE(reference->manifest()["plugin"].to_std_string(), plugin);
    }
}

//=============================================================================================================

void TestScan2xReferences::loadsEveryManifest_data()
{
    QTest::addColumn<QString>("plugin");
    for (const std::string& plugin : m_plugins) {
        QTest::newRow(plugin.c_str()) << QString::fromStdString(plugin);
    }
}

void TestScan2xReferences::loadsEveryManifest()
{
    QFETCH(QString, plugin);
    std::string error;
    const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / plugin.toStdString(), error);
    QVERIFY2(reference, error.c_str());
    const std::string problems = reference->check();
    QVERIFY2(problems.empty(), problems.c_str());
    QVERIFY(!reference->manifest()["notes"].to_array().empty());
    // Every capture has an entry for the plugin's settings and states what it produced
    for (const mne::JSONValue& run : reference->manifest()["captures"].to_array()) {
        QVERIFY(!run["settings"].to_object().empty());
        QVERIFY(!run["results"].to_object().empty());
    }
}

//=============================================================================================================

void TestScan2xReferences::readsTheFiffFiles()
{
    int files = 0;
    for (const std::string& plugin : m_plugins) {
        std::string error;
        const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / plugin, error);
        QVERIFY2(reference, error.c_str());
        for (const std::string& name : reference->names("files")) {
            const std::string kind = reference->manifest()["files"][name]["kind"].to_std_string();
            if (kind == "evoked") {
                const auto evoked = reference->evoked_set(name, error);
                QVERIFY2(evoked, error.c_str());
                QVERIFY(!evoked->evoked.empty());
                // The averages of the last emission, with the number of epochs the capture recorded
                const std::string id = name.substr(0, name.find('/'));
                const mne::JSONValue& nave = reference->capture(id)["results"]["nave"];
                for (const mne::Evoked& average : evoked->evoked) {
                    QVERIFY(average.data.allFinite());
                    QCOMPARE(average.nave, nave[average.comment].to_int(-1));
                }
            } else {
                QCOMPARE(kind, std::string("covariance"));
                const auto cov = reference->covariance(name, error);
                QVERIFY2(cov, error.c_str());
                QCOMPARE(static_cast<std::size_t>(cov->data.rows()), cov->names.size());
                QVERIFY(cov->data.isApprox(cov->data.transpose()));
                QVERIFY(cov->data.diagonal().minCoeff() >= 0.0);
            }
            ++files;
        }
    }
    QVERIFY(files > 0);
}

//=============================================================================================================

void TestScan2xReferences::matchesItself()
{
    for (const std::string& plugin : m_plugins) {
        std::string error;
        const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / plugin, error);
        QVERIFY2(reference, error.c_str());
        const std::string differences = scan2x::compare_references(*reference, *reference);
        QVERIFY2(differences.empty(), differences.c_str());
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
    QVERIFY2(bytes < 5u * 1024u * 1024u, qPrintable(QString("%1 bytes").arg(bytes)));
}

//=============================================================================================================

void TestScan2xReferences::comparesWithinTolerance()
{
    const Eigen::MatrixXd expected = (Eigen::MatrixXd(2, 2) << 1.0, -2.0, 0.5, 4.0).finished();
    const scan2x::Tolerance tolerance{.abs = 0.0, .rel = 1e-6, .compared = true, .per_row = false, .reason = "test"};
    std::string message;
    QVERIFY(scan2x::matches(expected, expected, tolerance, message));

    // The bound scales with the largest reference magnitude (4): 4e-6
    Eigen::MatrixXd actual = expected;
    actual(1, 0) += 3e-6;
    QVERIFY(scan2x::matches(actual, expected, tolerance, message));
    actual(1, 0) += 2e-6;
    QVERIFY(!scan2x::matches(actual, expected, tolerance, message));
    QVERIFY2(message.find("(1, 0)") != std::string::npos, message.c_str());

    // An absolute part covers values near zero
    const scan2x::Tolerance absolute{.abs = 1e-3, .rel = 0.0, .compared = true, .per_row = false, .reason = "test"};
    QVERIFY(scan2x::matches(Eigen::MatrixXd::Constant(2, 2, 5e-4), Eigen::MatrixXd::Zero(2, 2), absolute, message));
    QVERIFY(!scan2x::matches(Eigen::MatrixXd::Constant(2, 2, 2e-3), Eigen::MatrixXd::Zero(2, 2), absolute, message));

    // Another shape or values that are not finite never match
    QVERIFY(!scan2x::matches(Eigen::MatrixXd::Zero(2, 3), expected, tolerance, message));
    QVERIFY2(message.find("shape") != std::string::npos, message.c_str());
    actual = expected;
    actual(0, 0) = std::numeric_limits<double>::quiet_NaN();
    QVERIFY(!scan2x::matches(actual, expected, tolerance, message));
}

//=============================================================================================================

void TestScan2xReferences::scalesByRow()
{
    // Gradiometer (T/m) and EEG (V) rows: scaled together, the EEG magnitude would hide a 1 % error of the gradiometer
    const Eigen::MatrixXd expected = (Eigen::MatrixXd(2, 2) << 1e-12, 2e-12, 1e-5, 2e-5).finished();
    Eigen::MatrixXd actual = expected;
    actual(0, 1) *= 1.01;
    std::string message;
    QVERIFY(scan2x::matches(actual, expected, {.abs = 0.0, .rel = 1e-6, .compared = true, .per_row = false, .reason = "all"}, message));
    QVERIFY(!scan2x::matches(actual, expected, {.abs = 0.0, .rel = 1e-6, .compared = true, .per_row = true, .reason = "row"}, message));
    QVERIFY2(message.find("(0, 1)") != std::string::npos, message.c_str());
    actual(0, 1) = expected(0, 1) * (1.0 + 1e-7);
    QVERIFY(scan2x::matches(actual, expected, {.abs = 0.0, .rel = 1e-6, .compared = true, .per_row = true, .reason = "row"}, message));
}

//=============================================================================================================

void TestScan2xReferences::skipsValuesThatAreNotCompared()
{
    // A non-deterministic 2.x output only fixes the shape
    const scan2x::Tolerance shapeOnly{.abs = 0.0, .rel = 0.0, .compared = false, .per_row = false, .reason = "random"};
    std::string message;
    QVERIFY(scan2x::matches(Eigen::MatrixXd::Random(3, 4), Eigen::MatrixXd::Random(3, 4), shapeOnly, message));
    QVERIFY(!scan2x::matches(Eigen::MatrixXd::Random(4, 3), Eigen::MatrixXd::Random(3, 4), shapeOnly, message));
}

//=============================================================================================================

void TestScan2xReferences::roundTripsArrays()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const std::filesystem::path file = directory.filePath("values.f64").toStdString();
    const Eigen::MatrixXd values = (Eigen::MatrixXd(2, 3) << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0).finished();
    QVERIFY(scan2x::write_array(file, values));
    QCOMPARE(std::filesystem::file_size(file), static_cast<std::uintmax_t>(6 * sizeof(double)));
    std::string error;
    const auto read = scan2x::read_array(file, 2, 3, error);
    QVERIFY2(read, error.c_str());
    QCOMPARE(*read, values);
    // Column-major: the second value in the file is the first of the second row
    QCOMPARE((*scan2x::read_array(file, 6, 1, error))(1, 0), 4.0);
    QVERIFY(!scan2x::read_array(file, 3, 3, error));
    QVERIFY(error.find("3x3") != std::string::npos);
    QVERIFY(!scan2x::read_array(directory.filePath("missing.f64").toStdString(), 1, 1, error));
}

//=============================================================================================================

void TestScan2xReferences::reportsChangedReferences()
{
    // A copy of a reference whose array and results changed is reported with both differences
    QVERIFY(!m_plugins.empty());
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const std::filesystem::path copy = std::filesystem::path(directory.path().toStdString()) / "covariance";
    std::filesystem::copy(scan2x::reference_root() / "covariance", copy, std::filesystem::copy_options::recursive);
    std::string error;
    const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / "covariance", error);
    QVERIFY2(reference, error.c_str());

    const std::string name = reference->names("arrays").front();
    Eigen::MatrixXd changed = *reference->array(name, error);
    changed(0, 0) *= 1.001;
    QVERIFY(scan2x::write_array(copy / reference->manifest()["arrays"][name]["file"].to_std_string(), changed));
    std::string manifest = *scan2x::read_text(copy / "manifest.json");
    const std::string emissions = "\"emissions\": ";
    const auto at = manifest.find(emissions);
    QVERIFY(at != std::string::npos);
    manifest.insert(at + emissions.size(), "1");
    std::ofstream(copy / "manifest.json", std::ios::trunc) << manifest;

    const auto fresh = scan2x::ScanPluginReference::load(copy, error);
    QVERIFY2(fresh, error.c_str());
    const std::string differences = scan2x::compare_references(*fresh, *reference);
    QVERIFY2(differences.find(name) != std::string::npos, differences.c_str());
    QVERIFY2(differences.find("results of capture default differ") != std::string::npos, differences.c_str());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestScan2xReferences)
#include "test_scan2x_references.moc"
