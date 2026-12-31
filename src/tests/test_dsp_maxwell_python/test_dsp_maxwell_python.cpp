//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_maxwell_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Maxwell filtering of the MNE sample data against MNE-Python: maxwell_filter (SSS and tSSS),
 *           compute_maxwell_basis, find_bad_channels_maxwell, fit_sphere_to_headshape and the fine calibration.
 *
 * The expected values were generated with MNE-Python 1.13 (data/make_maxwell_oracle.py) along the tutorial
 * "Signal-space separation (SSS) and Maxwell filtering": sample_audvis_raw.fif cropped to 60 s, the fine calibration
 * sss_cal_mgh.dat and the cross-talk matrix ct_sparse_mgh.fif of the sample data. Compared are
 * mne.bem.fit_sphere_to_headshape, mne.preprocessing.compute_maxwell_basis (with and without calibration),
 * read_fine_calibration and write_fine_calibration, find_bad_channels_maxwell (with and without cross-talk and
 * calibration) and maxwell_filter (SSS with and without cross-talk and calibration, tSSS).
 *
 * What lands where (D45): find_bad_channels_maxwell finds MEG 2443, the known bad channel of the sample data, as
 * noisy, and no flat channel, as MNE-Python; MEG 2443 is reconstructed by maxwell_filter.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/dsp/sss/bad_channels_maxwell.h>
#include <mne/dsp/sss/fine_calibration.h>
#include <mne/dsp/sss/maxwell_filter.h>
#include <mne/io/raw_reader.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::RowVectorXd;
using Eigen::VectorXd;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

/** A matrix of rows of numbers; null is NaN. */
MatrixXd matrix_of(const JSONValue& rows)
{
    const JSONArray& array = rows.to_array();
    if (array.size() == 0) {
        return {};
    }
    MatrixXd matrix(static_cast<Index>(array.size()), static_cast<Index>(array[0].to_array().size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        const JSONArray& row = array[i].to_array();
        for (std::size_t j = 0; j < row.size() && static_cast<Index>(j) < matrix.cols(); ++j) {
            matrix(static_cast<Index>(i), static_cast<Index>(j)) = row[j].is_null() ? std::numeric_limits<double>::quiet_NaN() : row[j].to_double();
        }
    }
    return matrix;
}

VectorXd vector_of(const JSONValue& values)
{
    const JSONArray& array = values.to_array();
    VectorXd vector(static_cast<Index>(array.size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        vector(static_cast<Index>(i)) = array[i].to_double();
    }
    return vector;
}

std::vector<int> ints_of(const JSONValue& values)
{
    std::vector<int> ints;
    for (const JSONValue& value : values.to_array()) {
        ints.push_back(static_cast<int>(value.to_integer()));
    }
    return ints;
}

StringList strings_of(const JSONValue& values)
{
    StringList strings;
    for (const JSONValue& value : values.to_array()) {
        strings.emplace_back(value.to_std_string());
    }
    return strings;
}

/** Largest absolute difference relative to the largest absolute expected value; NaN must be NaN on both sides. */
double relative_error(const MatrixXd& actual, const MatrixXd& expected)
{
    if (actual.rows() != expected.rows() || actual.cols() != expected.cols()) {
        return std::numeric_limits<double>::infinity();
    }
    double largest = 0.0;
    double scale = 1e-300;
    for (Index i = 0; i < expected.size(); ++i) {
        const double a = actual.data()[i];
        const double e = expected.data()[i];
        if (std::isnan(a) || std::isnan(e)) {
            if (std::isnan(a) != std::isnan(e)) {
                return std::numeric_limits<double>::infinity();
            }
            continue;
        }
        largest = std::max(largest, std::abs(a - e));
        scale = std::max(scale, std::abs(e));
    }
    return largest / scale;
}

std::filesystem::path sss_file(const std::string& name)
{
    return resource_path("data") / "MNE-sample-data" / "SSS" / name;
}

} // namespace

//=============================================================================================================
/**
 * @brief Maxwell filtering of mne_dsp against MNE-Python on the sample data.
 */
class TestDspMaxwellPython
{
public:
    void initTestCase()
    {
        m_oracle = read_json(std::filesystem::path(DATA_DIR) / "maxwell_oracle.json");
        MNE_VERIFY(m_oracle.is_object());
        Expected<Raw> raw = read_raw(resource_path("data") / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif");
        MNE_VERIFY(raw.has_value());
        const int first = static_cast<int>(m_oracle["raw"]["first_samp"].to_integer());
        const int nTimes = static_cast<int>(m_oracle["raw"]["n_times"].to_integer());
        MatrixXd times;
        MNE_VERIFY(raw->read_raw_segment(m_data, times, first, first + nTimes - 1));
        m_info = raw->info;
        MNE_COMPARE(m_info.bads, strings_of(m_oracle["raw"]["bads"]));
        m_params.calibration = sss_file("sss_cal_mgh.dat");
        m_params.cross_talk = sss_file("ct_sparse_mgh.fif");
    }

    void fitSphereToHeadshape_matchesMnePython()
    {
        Eigen::Vector3d device;
        Expected<std::pair<double, Eigen::Vector3d>> sphere = fit_sphere_to_headshape(m_info, &device);
        MNE_VERIFY(sphere.has_value());
        const JSONValue& expected = m_oracle["sphere"];
        MNE_VERIFY(std::abs(sphere->first - expected["radius"].to_double()) < 1e-12);
        MNE_VERIFY(relative_error(sphere->second, vector_of(expected["origin_head"])) < 1e-10);
        MNE_VERIFY2(relative_error(device, vector_of(expected["origin_device"])) < 1e-10, std::format("{}", relative_error(device, vector_of(expected["origin_device"]))));
        Info empty = m_info;
        empty.dig.clear();
        MNE_VERIFY(!fit_sphere_to_headshape(empty).has_value());
    }

    void computeMaxwellBasis_matchesMnePython()
    {
        for (const bool calibrated : {false, true}) {
            MaxwellFilterParams params;
            params.ignore_ref = true;
            if (calibrated) {
                params.calibration = m_params.calibration;
            }
            Expected<MaxwellFilter::Basis> basis = compute_maxwell_basis(m_info, params);
            MNE_VERIFY(basis.has_value());
            const JSONValue& expected = m_oracle[calibrated ? "basis_calibrated" : "basis"];
            MNE_COMPARE(basis->reg_moments, ints_of(expected["reg_moments"]));
            MNE_COMPARE(basis->n_use_in, static_cast<int>(expected["n_use_in"].to_integer()));
            const double sError = relative_error(basis->S_decomp_full.colwise().norm().transpose(), vector_of(expected["s_column_norms"]));
            const double pError = relative_error(basis->pS_decomp.rowwise().norm(), vector_of(expected["ps_row_norms"]));
            MNE_VERIFY2(sError < 1e-9 && pError < 1e-8, std::format("calibrated {}: S {} pS {}", calibrated, sError, pError));
            for (const auto& [name, values] : expected["s_rows"].to_object()) {
                const int row = static_cast<int>(std::ranges::find(basis->meg_picks, m_info.channelIndex(name)) - basis->meg_picks.begin());
                const double rowError = relative_error(basis->S_decomp_full.row(row).transpose(), vector_of(values));
                MNE_VERIFY2(rowError < 1e-9, std::format("calibrated {}: S of {} {}", calibrated, std::string(name), rowError));
            }
        }
    }

    void fineCalibration_matchesMnePython()
    {
        Expected<FineCalibration> cal = FineCalibration::read(m_params.calibration);
        MNE_VERIFY(cal.has_value());
        const JSONValue& expected = m_oracle["fine_calibration"];
        const StringList names = strings_of(expected["ch_names"]);
        const MatrixXd locs = matrix_of(expected["locs"]);
        MNE_COMPARE(cal->size(), static_cast<int>(names.size()));
        for (int k = 0; k < cal->size(); ++k) {
            const FineCalibrationEntry& entry = cal->entries()[static_cast<std::size_t>(k)];
            MNE_COMPARE(std::format("MEG{:04}", entry.chNumber), names[static_cast<std::size_t>(k)]);
            VectorXd loc(12);
            loc << entry.position, entry.orientation.row(0).transpose(), entry.orientation.row(1).transpose(), entry.orientation.row(2).transpose();
            MNE_VERIFY((loc - locs.row(k).transpose()).cwiseAbs().maxCoeff() < 1e-12);
            MNE_VERIFY((entry.imbalance - vector_of(expected["imb_cals"][static_cast<std::size_t>(k)])).cwiseAbs().maxCoeff() < 1e-12);
        }
        // write_fine_calibration: the text MNE-Python writes of the same calibration
        const TemporaryDirectory dir;
        const std::filesystem::path written = dir.file_path("sss_cal.dat");
        MNE_VERIFY(cal->write(written).has_value());
        MNE_COMPARE(read_text_file(written).value(), read_text_file(std::filesystem::path(DATA_DIR) / "sss_cal_written.dat").value());
    }

    void findBadChannelsMaxwell_matchesMnePython()
    {
        for (const bool full : {true, false}) {
            Info info = m_info;
            info.bads.clear();
            BadChannelsMaxwellParams params;
            if (full) {
                params.maxwell = m_params;
            }
            Expected<BadChannelsMaxwell> bads = BadChannelsMaxwell::find(m_data, info, params);
            MNE_VERIFY(bads.has_value());
            const JSONValue& expected = m_oracle[full ? "bads" : "bads_plain"];
            MNE_COMPARE(bads->noisy, strings_of(expected["noisy"]));
            MNE_COMPARE(bads->flat, strings_of(expected["flat"]));
            MNE_COMPARE(bads->ch_names, strings_of(expected["ch_names"]));
            MNE_VERIFY(relative_error(bads->bins, matrix_of(expected["bins"])) < 1e-12);
            const double noisyError = relative_error(bads->scores_noisy, matrix_of(expected["scores_noisy"]));
            const double flatError = relative_error(bads->scores_flat, matrix_of(expected["scores_flat"]));
            MNE_VERIFY2(noisyError < 1e-7 && flatError < 1e-9, std::format("cross-talk and calibration {}: noisy {} flat {}", full, noisyError, flatError));
        }
        // D45: the known bad channel of the sample data
        MNE_COMPARE(strings_of(m_oracle["bads"]["noisy"]), StringList{"MEG 2443"});
    }

    void maxwellFilter_matchesMnePython()
    {
        Info info = m_info;
        info.bads = strings_of(m_oracle["sss_bads"]);
        const struct
        {
            const char* key;
            bool full;
            std::optional<double> st_duration;
        } variants[] = {{"sss_plain", false, std::nullopt}, {"tsss", true, 10.0}, {"sss", true, std::nullopt}};
        for (const auto& variant : variants) {
            MaxwellFilterParams params;
            if (variant.full) {
                params = m_params;
            }
            params.st_duration = variant.st_duration;
            if (variant.st_duration) {
                params.st_correlation = 0.9;
            }
            Info filteredInfo;
            Expected<MatrixXd> filtered = maxwell_filter(info, m_data, params, &filteredInfo);
            MNE_VERIFY2(filtered.has_value(), variant.key);
            const JSONValue& expected = m_oracle[variant.key];
            std::vector<int> meg;
            for (int k = 0; k < info.nchan; ++k) {
                if (info.chs[static_cast<std::size_t>(k)].kind == FIFFV_MEG_CH) {
                    meg.push_back(k);
                }
            }
            MatrixXd data(static_cast<Index>(meg.size()), filtered->cols());
            for (std::size_t k = 0; k < meg.size(); ++k) {
                data.row(static_cast<Index>(k)) = filtered->row(meg[k]);
            }
            const VectorXd squares = data.rowwise().squaredNorm();
            const VectorXd expectedSquares = vector_of(expected["sum_squares"]);
            const VectorXd sums = data.rowwise().sum();
            const VectorXd expectedSums = vector_of(expected["sum"]);
            double worst = 0.0;
            for (Index k = 0; k < squares.size(); ++k) {
                const double scale = std::sqrt(expectedSquares(k) * static_cast<double>(data.cols()));
                worst = std::max({worst, std::abs(squares(k) / expectedSquares(k) - 1.0), std::abs(sums(k) - expectedSums(k)) / scale});
            }
            MNE_VERIFY2(worst < 1e-8, std::format("{}: per channel {}", variant.key, worst));
            const int stride = static_cast<int>(m_oracle["stride"].to_integer());
            for (const auto& [name, values] : expected["traces"].to_object()) {
                const RowVectorXd row = filtered->row(info.channelIndex(name));
                const VectorXd trace = Eigen::Map<const VectorXd, 0, Eigen::InnerStride<>>(row.data(), (row.size() + stride - 1) / stride, Eigen::InnerStride<>(stride));
                const double traceError = relative_error(trace, vector_of(values));
                MNE_VERIFY2(traceError < 1e-8, std::format("{}: {} {}", variant.key, std::string(name), traceError));
            }
            MNE_COMPARE(filteredInfo.bads, strings_of(expected["bads"]));
            StringList projs;
            for (const Projection& proj : filteredInfo.projs) {
                projs.push_back(proj.desc);
            }
            MNE_COMPARE(projs, strings_of(expected["projs"]));
            // The non-MEG channels pass through
            const int eeg = info.channelIndex("EEG 001");
            MNE_VERIFY(filtered->row(eeg) == m_data.row(eeg));
        }
    }

    void maxwellFilter_rejectsBadInput()
    {
        MaxwellFilterParams params;
        params.int_order = 0;
        MNE_VERIFY(!maxwell_filter(m_info, m_data, params).has_value());
        params = {};
        params.bad_condition = "sometimes";
        MNE_VERIFY(!maxwell_filter(m_info, m_data, params).has_value());
        params = {};
        params.st_duration = 10.0;
        params.st_correlation = 1.5;
        MNE_VERIFY(!maxwell_filter(m_info, m_data, params).has_value());
        params = {};
        params.st_duration = 1000.0;
        MNE_VERIFY(!maxwell_filter(m_info, m_data, params).has_value());
        MNE_VERIFY(!maxwell_filter(m_info, m_data.topRows(10)).has_value());
        params = {};
        params.calibration = sss_file("missing.dat");
        MNE_VERIFY(!maxwell_filter(m_info, m_data, params).has_value());
        params = {};
        params.cross_talk = sss_file("sss_cal_mgh.dat");
        MNE_VERIFY(!maxwell_filter(m_info, m_data, params).has_value());
        params = {};
        params.int_order = 16;
        params.ext_order = 8;
        MNE_VERIFY(!maxwell_filter(m_info, m_data, params).has_value());
        // An explicit origin and no regularisation
        params = {};
        params.origin = Eigen::Vector3d(0.0, 0.0, 0.04);
        params.regularize = false;
        params.bad_condition = "warning";
        Expected<MatrixXd> filtered = maxwell_filter(m_info, m_data, params);
        MNE_VERIFY(filtered.has_value() && filtered->allFinite());
        MNE_VERIFY(!BadChannelsMaxwell::find(m_data.topRows(5), m_info).has_value());
    }

private:
    JSONDocument m_oracle;
    Info m_info;
    MatrixXd m_data;
    MaxwellFilterParams m_params;
};

MNE_TEST_MAIN(TestDspMaxwellPython,
              MNE_TEST(fitSphereToHeadshape_matchesMnePython),
              MNE_TEST(computeMaxwellBasis_matchesMnePython),
              MNE_TEST(fineCalibration_matchesMnePython),
              MNE_TEST(findBadChannelsMaxwell_matchesMnePython),
              MNE_TEST(maxwellFilter_matchesMnePython),
              MNE_TEST(maxwellFilter_rejectsBadInput))
