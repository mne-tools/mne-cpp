//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_covariance_stream_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The running covariance of CovarianceStream on the sample recording equals MNE-Python's
 *           compute_raw_covariance for every channel type.
 *
 * The expected values were generated with MNE-Python (data/make_covariance_oracle.py, data/covariance_oracle.json):
 * mne.compute_raw_covariance(raw, method="empirical", reject=None) of the MEG and EEG channels (bad ones included) of
 * the first 12000 samples of sample_audvis_raw.fif, which equals numpy.cov of them: gradiometers (T/m),
 * magnetometers (T) and EEG (V) in one matrix, each channel's mean removed, divided by the number of samples minus
 * one, the projectors of the measurement info carried but not applied.
 *
 * Tolerance and why. The node sums the same double-precision samples in blocks (Chan, Golub and LeVeque's pairwise
 * update) where numpy sums them at once, and the oracle keeps 17 significant digits: every entry agrees within 1e-10
 * of the geometric mean of the two channels' standard deviations squared, so a magnetometer entry (1e-25 T²) is
 * checked on its own scale, not on the EEG's (1e-10 V²).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/core/covariance.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/engine/node.h>
#include <mne/engine/node_registry.h>
#include <mne/engine/nodes/covariance_stream.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr double kTolerance = 1e-10;

/** @return The oracle of MNE-Python. */
JSONObject oracle()
{
    const Expected<std::string> text = read_text_file(std::filesystem::path(DATA_DIR) / "covariance_oracle.json");
    const JSONDocument document = JSONDocument::from_json(text ? *text : std::string());
    return document.is_object() ? document.object() : JSONObject();
}

/** @return The numbers of a JSON array. */
VectorXd numbers(const JSONValue& array)
{
    const JSONArray& list = array.to_array();
    VectorXd values(static_cast<Index>(list.size()));
    for (std::size_t i = 0; i < list.size(); ++i) {
        values(static_cast<Index>(i)) = list[i].to_double();
    }
    return values;
}

/** @brief The samples of the oracle as the replay reads them: calibrated, every channel, no projector applied. */
struct Segment
{
    std::shared_ptr<Info> info;
    MatrixXd data;
};

std::optional<Segment> segment(const JSONObject& expected)
{
    auto raw = read_raw_fif(mne::executable_dir() / ".." / "resources" / "data" / expected["file"].to_std_string());
    if (!raw) {
        return std::nullopt;
    }
    Segment result;
    result.info = std::make_shared<Info>(raw->info);
    MatrixXd times;
    const auto samples = static_cast<int>(expected["samples"].to_integer());
    if (!raw->read_raw_segment(result.data, times, raw->first_samp, raw->first_samp + samples - 1)) {
        return std::nullopt;
    }
    return result;
}

/**
 * Compares @p cov with the oracle: channels, nfree, projectors, the variance of every channel and the covariance of
 * every subset_step-th channel, each entry on the scale of its two channels.
 */
void compare(const Covariance& cov, const JSONObject& expected)
{
    MNE_VERIFY(cov.names == expected["names"].to_array().to_string_list());
    const VectorXd variances = numbers(expected["variances"]);
    MNE_COMPARE(cov.data.rows(), variances.size());
    const StringList types = expected["types"].to_array().to_string_list();
    for (const std::string type : {"grad", "mag", "eeg"}) {
        double worst = 0.0;
        double ratio = 1.0;
        for (Index i = 0; i < variances.size(); ++i) {
            if (types[static_cast<std::size_t>(i)] == type) {
                const double error = std::abs(cov.data(i, i) - variances(i)) / variances(i);
                if (error > worst) {
                    worst = error;
                    ratio = cov.data(i, i) / variances(i);
                }
            }
        }
        MNE_VERIFY2(worst <= kTolerance, std::format("{}: variance {} of MNE-Python's", type, ratio).c_str());
    }

    const auto step = static_cast<Index>(expected["subset_step"].to_integer());
    const VectorXd subset = numbers(expected["subset"]);
    const Index n = (variances.size() + step - 1) / step;
    MNE_COMPARE(subset.size(), n * n);
    double worst = 0.0;
    for (Index col = 0; col < n; ++col) {
        for (Index row = 0; row < n; ++row) {
            const double scale = std::sqrt(variances(row * step) * variances(col * step));
            worst = std::max(worst, std::abs(cov.data(row * step, col * step) - subset(col * n + row)) / scale);
        }
    }
    MNE_VERIFY2(worst <= kTolerance, std::format("covariances of mixed types: {} of their scale", worst).c_str());

    // The degrees of freedom of numpy.cov, and the projectors carried, not applied
    MNE_COMPARE(static_cast<std::int64_t>(cov.nfree), expected["nfree"].to_integer());
    StringList projectors;
    for (const Projection& proj : cov.projs) {
        projectors.push_back(proj.desc);
    }
    MNE_VERIFY(projectors == expected["projectors"].to_array().to_string_list());
}

} // namespace

//=============================================================================================================
/**
 * @brief CovarianceStream against MNE-Python's compute_raw_covariance on the sample recording.
 */
class TestEngineCovarianceStreamPython
{
public:
    void initTestCase();
    void publishesTheCovarianceOfMnePython();
    void givesTheCovarianceOfMnePythonForAnyBlocks();

private:
    JSONObject m_expected;
    std::optional<Segment> m_segment;
};

//=============================================================================================================

void TestEngineCovarianceStreamPython::initTestCase()
{
    m_expected = oracle();
    MNE_VERIFY(!m_expected.empty());
    m_segment = segment(m_expected);
    MNE_VERIFY(m_segment.has_value());
}

//=============================================================================================================

void TestEngineCovarianceStreamPython::publishesTheCovarianceOfMnePython()
{
    // The node as MNE Scan runs it: every channel of the stream in blocks of 100, every sample weighed the same
    auto created = NodeRegistry::instance().create("covariance_stream", JSONObject{{"half_life", 0.0}, {"publish_interval", 0.0}});
    MNE_VERIFY2(created, created ? "" : created.error().message.c_str());
    auto node = std::dynamic_pointer_cast<CovarianceStream>(*created);
    MNE_VERIFY(node != nullptr);
    const Info& info = *m_segment->info;
    const std::array inputs{SignalInfo{.channels = info.nchan, .sfreq = info.sfreq, .info = m_segment->info, .geometry = {}}};
    constexpr Index kBlock = 100;
    MNE_VERIFY(node->prepare(inputs, kBlock).has_value());
    for (Index first = 0; first < m_segment->data.cols(); first += kBlock) {
        const MatrixXd block = m_segment->data.middleCols(first, kBlock);
        const std::array views{BlockView(block.data(), block.rows(), block.cols(), static_cast<std::uint64_t>(first), info.sfreq)};
        MNE_VERIFY(node->process(views, {}).has_value());
    }
    Covariance published;
    MNE_VERIFY(node->latest(published) > 0);
    compare(published, m_expected);
}

//=============================================================================================================

void TestEngineCovarianceStreamPython::givesTheCovarianceOfMnePythonForAnyBlocks()
{
    // Blocks of every channel (picked to the MEG and EEG ones) of uneven sizes
    CovarianceStream stream(*m_segment->info);
    const MatrixXd& data = m_segment->data;
    Index first = 0;
    for (const Index size : {1, 7, 333, 4096, 59}) {
        stream.update(data.middleCols(first, size));
        first += size;
    }
    stream.update(data.rightCols(data.cols() - first));
    const std::optional<Covariance> cov = stream.covariance();
    MNE_VERIFY(cov.has_value());
    compare(*cov, m_expected);
}

MNE_TEST_MAIN(TestEngineCovarianceStreamPython, MNE_TEST(publishesTheCovarianceOfMnePython), MNE_TEST(givesTheCovarianceOfMnePythonForAnyBlocks))
