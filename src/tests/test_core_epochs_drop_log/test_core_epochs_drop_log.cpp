//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_core_epochs_drop_log.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Epochs::selection, Epochs::drop_log and Epochs::resetIndex() against MNE-Python.
 *
 * The expected values were generated with MNE-Python 1.13.2 (data/make_drop_log_oracle.py, drop_log_oracle.json):
 * mne.Epochs of the left-ear tones (event 1) of the MNE sample data from -0.2 to 0.5 s with the peak-to-peak limits
 * eeg 150 uV, eog 250 uV, grad 4000 fT/cm and mag 4 pT, without projection, and a tone 0.1 s after the start and one
 * 0.3 s before the end of the recording; its selection and drop_log (IGNORED for the other events, NO_DATA and
 * TOO_SHORT for the tones at the ends, the channels over their limit), and both after mne.Epochs.reset_index
 * (reset_drop_log_selection before MNE-Python 1.13, now a legacy alias of it).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/core/epochs.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

JSONDocument read_oracle()
{
    std::ifstream in(DROP_LOG_ORACLE_FILE);
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

std::vector<int> integers(const JSONValue& value)
{
    std::vector<int> out;
    for (const JSONValue& entry : value.to_array()) {
        out.push_back(static_cast<int>(entry.to_integer()));
    }
    return out;
}

std::vector<std::vector<std::string>> log_of(const JSONValue& value)
{
    std::vector<std::vector<std::string>> out;
    for (const JSONValue& entry : value.to_array()) {
        std::vector<std::string> reasons;
        for (const JSONValue& reason : entry.to_array()) {
            reasons.push_back(reason.to_std_string());
        }
        out.push_back(reasons);
    }
    return out;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestCoreEpochsDropLog
 *
 * @brief Tests the selection and drop log of epochs and their reset against MNE-Python.
 */
class TestCoreEpochsDropLog
{
public:
    void initTestCase();
    void testSelectionAndDropLog();
    void testResetIndex();
    void testUserRejection();

private:
    JSONDocument m_oracle;
    Epochs m_epochs;
};

//=============================================================================================================

void TestCoreEpochsDropLog::initTestCase()
{
    m_oracle = read_oracle();
    const Raw raw = read_raw_fif(resource_path("data") / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif").value();
    const JSONArray& rows = m_oracle["events"].to_array();
    Eigen::MatrixXi events(static_cast<Eigen::Index>(rows.size()), 3);
    for (std::size_t e = 0; e < rows.size(); ++e) {
        for (std::size_t j = 0; j < 3; ++j) {
            events(static_cast<Eigen::Index>(e), static_cast<Eigen::Index>(j)) = static_cast<int>(rows.at(e).to_array().at(j).to_integer());
        }
    }
    std::map<std::string, double> reject;
    for (const char* type : {"eeg", "eog", "grad", "mag"}) {
        reject[type] = m_oracle["reject"][type].to_double();
    }
    m_epochs = Epochs::readEpochs(raw,
                                  events,
                                  static_cast<float>(m_oracle["tmin"].to_double()),
                                  static_cast<float>(m_oracle["tmax"].to_double()),
                                  static_cast<std::int32_t>(m_oracle["event_id"].to_integer()),
                                  reject);
    m_epochs.dropRejected();
}

//=============================================================================================================

void TestCoreEpochsDropLog::testSelectionAndDropLog()
{
    MNE_COMPARE(static_cast<std::int64_t>(m_epochs.size()), m_oracle["n_epochs"].to_integer());
    MNE_COMPARE(m_epochs.selection, integers(m_oracle["selection"]));
    const std::vector<std::vector<std::string>> expected = log_of(m_oracle["drop_log"]);
    MNE_COMPARE(m_epochs.drop_log.size(), expected.size());
    int differ = 0;
    for (std::size_t e = 0; e < expected.size() && e < m_epochs.drop_log.size(); ++e) {
        if (m_epochs.drop_log[e] != expected[e]) {
            std::printf("event %zu: %zu reasons, MNE-Python %zu\n", e, m_epochs.drop_log[e].size(), expected[e].size());
            ++differ;
        }
    }
    std::printf("%zu epochs of %zu events; %d drop log entries differ from MNE-Python\n", m_epochs.size(), expected.size(), differ);
    MNE_COMPARE(differ, 0);
}

//=============================================================================================================

void TestCoreEpochsDropLog::testResetIndex()
{
    Epochs reset = m_epochs;
    reset.resetIndex();
    MNE_COMPARE(reset.selection, integers(m_oracle["reset_selection"]));
    MNE_COMPARE(reset.drop_log, log_of(m_oracle["reset_drop_log"]));
    MNE_COMPARE(reset.size(), m_epochs.size());
}

//=============================================================================================================

void TestCoreEpochsDropLog::testUserRejection()
{
    // An epoch the user excludes is dropped with the reason USER (mne.Epochs.drop)
    Epochs epochs = m_epochs;
    epochs[2]->bUserReject = true;
    const int event = epochs.selection[2];
    epochs.dropRejected();
    MNE_COMPARE(epochs.size(), m_epochs.size() - 1);
    MNE_COMPARE(epochs.drop_log[static_cast<std::size_t>(event)], std::vector<std::string>{"USER"});
    MNE_VERIFY(std::ranges::find(epochs.selection, event) == epochs.selection.end());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestCoreEpochsDropLog, MNE_TEST(testSelectionAndDropLog), MNE_TEST(testResetIndex), MNE_TEST(testUserRejection))
