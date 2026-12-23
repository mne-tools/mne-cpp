//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     cmne.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Contextual Minimum-Norm Estimate (CMNE) inverse solver — deep-learning-corrected dSPM (Dinh et al. 2021).
 *
 * @ref mne::CMNE implements the CMNE algorithm of Dinh et al.,
 * "Contextual MEG and EEG Source Estimates Using Spatiotemporal LSTM
 * Networks" (2021), and matches the reference
 * implementation, the @c cmne Python package (0.2.1). The static @c compute
 * method combines a closed-form dSPM kernel with the contextual re-weighting
 * of Eqs. 9-13: the dSPM estimate is rectified and z-scored (q), and for
 * t >= k an LSTM, run through the InferenceModel interface of mne_ml, predicts the next estimate from the
 * previous k contextual estimates b; q_t is weighted by the max-normalised
 * |prediction|. Without a model the paper's control estimate is returned. The
 * model is loaded with InferenceBackendRegistry, so mne_inv links no inference
 * runtime: a program that runs CMNE with an ONNX model links mne_ml_onnx and
 * calls @c mne::register_onnx_backend() first. The
 * @c train_lstm helper drives the Python training pipeline
 * (@c scripts/ml/training/train_cmne_lstm.py) through
 * @ref mne::PythonRunner so the full train-and-deploy cycle is
 * reachable from C++ without leaving the mne-cpp process.
 */

#ifndef INV_CMNE_H
#define INV_CMNE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../inv_global.h"
#include "../source_estimate.h"
#include "cmne_settings.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

#ifndef WASMBUILD
namespace mne
{
struct PythonRunnerResult;
}
#endif

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Contextual Minimum Norm Estimate (CMNE) inverse solver.
 *
 * Implements the method described by Christoph Dinh, John G. Samuelsson, Alexander Hunold,
 * Matti S. Hämäläinen and Sheraz Khan in "Contextual MEG and EEG Source Estimates Using
 * Spatiotemporal LSTM Networks" (2021), https://doi.org/10.3389/fnins.2021.552666.
 *
 * @brief CMNE inverse solver
 *
 * @snippet ex_inverse_cmne/main.cpp inv_cmne_usage
 */
class INVSHARED_EXPORT CMNE
{
public:
    //=========================================================================================================
    /**
     * Compute CMNE inverse solution.
     *
     * @param[in] matEvoked      Evoked data (n_channels x n_times).
     * @param[in] matGain        Forward gain matrix (n_channels x n_sources).
     * @param[in] matNoiseCov    Noise covariance (n_channels x n_channels).
     * @param[in] matSrcCov      Source covariance (n_sources x n_sources, diagonal).
     * @param[in] settings       CMNE settings.
     *
     * @return CMNE containing dSPM and CMNE source estimates.
     */
    static CMNE compute(
        const Eigen::MatrixXd& matEvoked,
        const Eigen::MatrixXd& matGain,
        const Eigen::MatrixXd& matNoiseCov,
        const Eigen::MatrixXd& matSrcCov,
        const CMNESettings& settings);

    //=========================================================================================================
    /**
     * Contextual estimate of Eqs. 9-13, as cmne.apply_cmne with normalised weights.
     *
     * The model must be exported by cmne.export_onnx: look-back, source count and
     * rectification are read from its @c cmne_config metadata.
     *
     * @param[in] matDspmData    Signed dSPM estimate (n_sources x n_times).
     * @param[in] onnxModelPath  Path to the ONNX model.
     * @param[out] sensing       q_t (Eq. 9).
     * @param[out] prediction    LSTM prediction (q_t for the first k samples).
     * @param[out] cmne          Contextual estimate b_t.
     *
     * The model is loaded with InferenceBackendRegistry; for an ONNX model the program registers the backend of
     * mne_ml_onnx first (@c mne::register_onnx_backend()). Without it, the model cannot be loaded.
     *
     * @return False if the model cannot be loaded (no registered backend, missing or invalid file), does not
     *         fit the data, or there are no more than k samples.
     */
    static bool applyCmne(const Eigen::MatrixXd& matDspmData,
                          const std::string& onnxModelPath,
                          Eigen::MatrixXd& sensing,
                          Eigen::MatrixXd& prediction,
                          Eigen::MatrixXd& cmne);

    //=========================================================================================================
    /**
     * Control estimate of the paper (cmne.control_estimate): q_t times the mean of
     * q over the previous @p lookBack samples, without an LSTM.
     *
     * @param[in] matDspmData    Signed dSPM estimate (n_sources x n_times).
     * @param[in] lookBack       Window length k.
     *
     * @return Control estimate (n_sources x n_times).
     */
    static Eigen::MatrixXd controlEstimate(const Eigen::MatrixXd& matDspmData, int lookBack);

    //=========================================================================================================
    /**
     * Rectify and z-score each source over time (Eq. 9).
     *
     * @param[in] matStcData     Source data (n_sources x n_times).
     *
     * @return |x| standardised per row; constant rows are centred only.
     */
    static Eigen::MatrixXd zScoreRectify(const Eigen::MatrixXd& matStcData);

    //=========================================================================================================
#ifndef WASMBUILD
    /**
     * Train the CMNE LSTM model by invoking the Python training script.
     *
     * This is a convenience wrapper that calls
     * ``scripts/ml/training/train_cmne_lstm.py`` via mne::PythonRunner.
     * The heavy lifting (PyTorch LSTM training + ONNX export) happens in
     * Python; C++ only launches the process and streams its output.
     *
     * @param[in] fwdPath        Path to forward solution FIFF file.
     * @param[in] covPath        Path to noise covariance FIFF file.
     * @param[in] epochsPath     Path to epochs FIFF file.
     * @param[in] outOnnxPath    Desired output path for the ONNX model.
     * @param[in] settings       CMNE settings (look-back, method, SNR are forwarded).
     * @param[in] gtStcPrefix    Ground-truth STC prefix (optional; empty = simulation mode).
     * @param[in] hiddenSize     LSTM hidden dimension (default 256).
     * @param[in] numLayers      LSTM layers (default 1).
     * @param[in] trainEpochs    Number of training epochs (default 50).
     * @param[in] learningRate   Learning rate (default 1e-3).
     * @param[in] batchSize      Batch size (default 64).
     * @param[in] finetuneOnnxPath  Existing ONNX model to fine-tune from (optional).
     * @param[in] pythonExe      Python interpreter (default "python3").
     *
     * @return PythonRunnerResult with exit code, captured output and progress.
     */
    static mne::PythonRunnerResult train_lstm(
        const std::filesystem::path& fwdPath,
        const std::filesystem::path& covPath,
        const std::filesystem::path& epochsPath,
        const std::filesystem::path& outOnnxPath,
        const CMNESettings& settings,
        const std::string& gtStcPrefix = {},
        int hiddenSize = 256,
        int numLayers = 1,
        int trainEpochs = 50,
        double learningRate = 1e-3,
        int batchSize = 64,
        const std::filesystem::path& finetuneOnnxPath = {},
        const std::string& pythonExe = "python3");
#endif

    //=========================================================================================================
    // Results, set by compute()

    SourceEstimate stcDspm;        /**< Uncorrected dSPM estimate; one row per column of the gain, without vertices (the caller sets them from its source space), as the other estimates. */
    SourceEstimate stcSensing;     /**< Rectified, z-scored dSPM q_t (Eq. 9). */
    SourceEstimate stcCmne;        /**< Contextual estimate b_t (Eqs. 10-13), or the control estimate without a model. */
    SourceEstimate stcLstmPredict; /**< Raw LSTM prediction (q_t for the first k samples). */
    Eigen::MatrixXd matKernelDspm; /**< Static dSPM kernel (n_sources x n_channels). */

private:
    //=========================================================================================================
    /**
     * Compute dSPM kernel.
     *
     * @param[in] matGain        Forward gain matrix (n_channels x n_sources).
     * @param[in] matNoiseCov    Noise covariance (n_channels x n_channels).
     * @param[in] matSrcCov      Source covariance (n_sources x n_sources).
     * @param[in] lambda2        Tikhonov regularisation parameter.
     *
     * @return dSPM kernel (n_sources x n_channels).
     */
    static Eigen::MatrixXd computeDspmKernel(
        const Eigen::MatrixXd& matGain,
        const Eigen::MatrixXd& matNoiseCov,
        const Eigen::MatrixXd& matSrcCov,
        double lambda2);

    static Eigen::MatrixXd standardize(const Eigen::MatrixXd& matStcData);
};

} // namespace mne

#endif // INV_CMNE_H
