//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ica.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    FastICA-based independent component analysis for MEG / EEG artifact removal.
 *
 * Independent Component Analysis recovers a set of statistically independent
 * latent sources from their linear, instantaneous mixture at the sensors.
 * This class implements the deflationary FastICA algorithm of Hyvärinen and
 * Oja: after centring and PCA-whitening the data to remove second-order
 * correlations, each component direction is found one at a time as the
 * fixed point of the @c logcosh / @c tanh contrast function, with Gram–
 * Schmidt deflation against previously extracted components to guarantee
 * orthogonality.
 *
 * In a typical MEG / EEG pipeline the extracted components carry topographies
 * and time courses that often map cleanly onto physiological artifacts —
 * cardiac field, ocular blinks and saccades, EMG bursts — which can then
 * be zeroed in component space before back-projection to the sensors.
 *
 * Reference: A. Hyvärinen and E. Oja, "Independent Component Analysis:
 * Algorithms and Applications", Neural Networks 13(4-5):411-430 (2000).
 */

#ifndef ICA_DSP_H
#define ICA_DSP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/core/info.h>
#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief How ICA::fit decomposes a recording: the parameters of mne.preprocessing.ICA.
 *
 * @since 3.0.0
 */
struct DSPSHARED_EXPORT ICAParameters
{
    int n_components = 0;                        /**< The components to fit; 0 to choose them by variance. */
    double variance = 0.0;                       /**< With n_components 0: as many PCA components as explain this fraction (0, 1) of the variance; 0 for every non-zero one (0.999999). */
    std::string method = "fastica";              /**< "fastica" (scikit-learn's FastICA, parallel, logcosh) or "infomax" (MNE-Python's infomax). */
    bool extended = false;                       /**< infomax: the extended infomax of sub- and super-Gaussian sources (fit_params extended). */
    std::optional<std::uint32_t> random_state{}; /**< The seed of numpy.random.RandomState; none for a random one. */
    int max_iter = 0;                            /**< Iterations; 0 for "auto": 1000 for fastica, 500 for infomax. */
    double tol = 1e-4;                           /**< fastica: the tolerance of the fixed point. */
};

//=============================================================================================================
/**
 * @brief The components ICA::find_bads_eog or ICA::find_bads_ecg labelled, as their (indices, scores).
 *
 * @since 3.0.0
 */
struct DSPSHARED_EXPORT ICABads
{
    std::vector<int> indices;            /**< The components, the largest absolute score first. */
    std::vector<Eigen::VectorXd> scores; /**< The score of every component, one vector per target channel. */
};

//=============================================================================================================
/**
 * @brief Independent Component Analysis, as mne.preprocessing.ICA: fitted by run() (FastICA, deflationary, logcosh
 * nonlinearity), by ExtendedInfomax::compute() or by PicardICA::run(), and then holding the mixing and unmixing
 * matrices and the source time series. The relationship is:
 *   sources   = unmixing  * (data - mean)
 *   data_recon = mixing   * sources + mean
 *
 * @snippet ex_dsp_preprocessing/main.cpp ica_run
 */
class DSPSHARED_EXPORT ICA
{
public:
    //=========================================================================================================
    /**
     * Fit FastICA on the given data matrix.
     *
     * @param[in] matData       Input data (n_channels x n_samples). Each row is one sensor channel.
     * @param[in] nComponents   Number of independent components to extract.
     *                          Pass -1 (default) to use all channels.
     * @param[in] maxIter       Maximum iterations per component (default 200).
     * @param[in] tol           Convergence tolerance on |w_new · w_old| - 1 (default 1e-4).
     * @param[in] randomSeed    Seed for the random weight initialisation (default 42).
     *
     * @return The fitted ICA with its mixing/unmixing matrices and source time series.
     */
    static ICA run(const Eigen::MatrixXd& matData,
                   int nComponents = -1,
                   int maxIter = 200,
                   double tol = 1e-4,
                   int randomSeed = 42);

    //=========================================================================================================
    /**
     * Project new data through a previously fitted unmixing matrix.
     * The same mean centering as during fitting is applied.
     *
     * @param[in] matData   New data (n_channels x n_samples), same channel order as training data.
     *
     * @return Source matrix (n_components x n_samples).
     */
    Eigen::MatrixXd applyUnmixing(const Eigen::MatrixXd& matData) const;

    //=========================================================================================================
    /**
     * Reconstruct sensor-space data after suppressing selected components.
     * The excluded component(s) are zeroed in source space before back-projection.
     *
     * @param[in] matData            Original sensor data (n_channels x n_samples), fitted on itself or on a
     *                               representative segment.
     * @param[in] excludedComponents 0-based indices of components to suppress (e.g. ECG, EOG artifacts).
     *
     * @return Cleaned sensor data (n_channels x n_samples).
     */
    Eigen::MatrixXd excludeComponents(const Eigen::MatrixXd& matData,
                                      const std::vector<int>& excludedComponents) const;


    //=========================================================================================================
    /**
     * Fits ICA to a recording as mne.preprocessing.ICA(...).fit(raw): the channels are scaled by the standard
     * deviation of their channel type (the pre-whitener), the active projectors of @p raw_info applied, the data
     * decomposed by PCA (whitened, signs as scikit-learn's svd_flip), the first n_components PCA components
     * unmixed by FastICA or infomax from numpy.random.RandomState(random_state), and the components sorted by
     * explained variance.
     *
     * @param[in] raw_info     The measurement info of @p data.
     * @param[in] data         The recording, one row per channel of @p raw_info (high-pass filtered, e.g. at 1 Hz).
     * @param[in] parameters   The parameters of mne.preprocessing.ICA.
     * @param[in] picks        The channels to fit; empty for the good data channels (MEG and EEG), as picks=None.
     *
     * @return The fitted ICA, or an error for repeated or out-of-range picks, zero variance, or more
     *         requested components than the numerical rank of the centred data permits.
     *
     * @since 3.0.0
     */
    static Expected<ICA> fit(const Info& raw_info, const Eigen::MatrixXd& data, const ICAParameters& parameters = {}, const std::vector<int>& picks = {});

    //=========================================================================================================
    /**
     * @param[in] raw_info   The measurement info of @p data; it holds every fitted channel.
     * @param[in] data   The recording, one row per channel of @p raw_info.
     *
     * @return The sources (n_components x samples), as ica.get_sources(raw).get_data().
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<Eigen::MatrixXd> get_sources(const Info& raw_info, const Eigen::MatrixXd& data) const;

    //=========================================================================================================
    /**
     * Removes components from a recording as ica.apply(raw, include, exclude): the fitted channels are
     * reconstructed from the kept ICA components and from every PCA component beyond them; the other channels
     * stay as they are.
     *
     * @param[in] raw_info  The measurement info of @p data.
     * @param[in] data      The recording, one row per channel of @p raw_info.
     * @param[in] removed   The components to remove (exclude); none for the exclude member.
     * @param[in] kept      The components to keep (include); when not empty, every other one is removed.
     *
     * @return The cleaned recording.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<Eigen::MatrixXd> apply(const Info& raw_info,
                                                  const Eigen::MatrixXd& data,
                                                  const std::optional<std::vector<int>>& removed = std::nullopt,
                                                  const std::vector<int>& kept = {}) const;

    /** @return The topographies of the components (fitted channels x components), as ica.get_components(). @since 3.0.0 */
    [[nodiscard]] Eigen::MatrixXd get_components() const;

    /** @return The type of every fitted channel ("mag", "grad", "eeg", ...), as ica.get_channel_types(). @since 3.0.0 */
    [[nodiscard]] std::vector<std::string> get_channel_types() const;

    //=========================================================================================================
    /**
     * @param[in] raw_info     The measurement info of @p data.
     * @param[in] data         The recording, one row per channel of @p raw_info.
     * @param[in] components   The components; empty for all.
     * @param[in] ch_types     The channel types ("mag", "grad", "eeg"); empty for every data channel type of @p raw_info.
     *
     * @return Per channel type the fraction of the variance the components explain, as
     *         ica.get_explained_variance_ratio(raw, components, ch_type).
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<std::map<std::string, double>> get_explained_variance_ratio(const Info& raw_info,
                                                                                       const Eigen::MatrixXd& data,
                                                                                       const std::vector<int>& components = {},
                                                                                       const std::vector<std::string>& ch_types = {}) const;

    //=========================================================================================================
    /**
     * Scores every source against a target as ica.score_sources(raw, target, "pearsonr", l_freq, h_freq): the
     * Pearson correlation, after band-pass filtering both (zero-double FIR, Hann, firwin2, 10 s) when both edges
     * are given.
     *
     * @param[in] raw_info The measurement info of @p data.
     * @param[in] data     The recording, one row per channel of @p raw_info.
     * @param[in] target   The target time course, one value per sample of @p data.
     * @param[in] l_freq   High-pass edge in Hz; negative for no filter.
     * @param[in] h_freq   Low-pass edge in Hz; negative for no filter.
     *
     * @return One score per component.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<Eigen::VectorXd> score_sources(const Info& raw_info, const Eigen::MatrixXd& data, const Eigen::RowVectorXd& target, double l_freq = -1.0, double h_freq = -1.0) const;

    //=========================================================================================================
    /**
     * Finds the components of eye blinks and movements as ica.find_bads_eog(raw, ch_name, threshold, l_freq,
     * h_freq, measure): the sources correlated with each EOG channel (band-pass @p l_freq - @p h_freq), the
     * outliers of the absolute correlation by iterated z-scores ("zscore") or above @p threshold
     * ("correlation"). Records them in labels ("eog", "eog/<i>/<channel>").
     *
     * @param[in] raw_info   The measurement info of @p data.
     * @param[in] data       The recording, one row per channel of @p raw_info.
     * @param[in] ch_names   The EOG channels; empty for every good EOG channel of @p raw_info.
     * @param[in] threshold  The z-score or correlation limit; negative for "auto" (3 or 0.9).
     * @param[in] l_freq     High-pass edge in Hz.
     * @param[in] h_freq     Low-pass edge in Hz.
     * @param[in] measure    "zscore" or "correlation".
     *
     * @return The components and the scores, or why there are none.
     *
     * @since 3.0.0
     */
    Expected<ICABads> find_bads_eog(const Info& raw_info,
                                    const Eigen::MatrixXd& data,
                                    const std::vector<std::string>& ch_names = {},
                                    double threshold = 3.0,
                                    double l_freq = 1.0,
                                    double h_freq = 10.0,
                                    const std::string& measure = "zscore");

    //=========================================================================================================
    /**
     * Finds the components of the heart beat as ica.find_bads_ecg(raw, ch_name, threshold, l_freq=8, h_freq=16,
     * method, measure): "ctps" (the default) epochs the recording around the heart beats (-0.5 to 0.5 s, found
     * in the ECG channel or the mean of the magnetometers band-passed @p l_freq - @p h_freq) and keeps the
     * components whose cross-trial phase statistic reaches @p threshold; "correlation" correlates the sources
     * with the ECG as find_bads_eog does. Records them in labels ("ecg", "ecg/<channel>").
     *
     * @param[in] raw_info    The measurement info of @p data.
     * @param[in] data        The recording, one row per channel of @p raw_info.
     * @param[in] ch_name     The ECG channel; empty for the first good ECG channel, else the magnetometers' mean.
     * @param[in] threshold   The limit; negative for "auto" (ctps: CTPS_AUTO_THRESHOLD; correlation: 3 or 0.9).
     * @param[in] score_method "ctps" or "correlation" (method).
     * @param[in] l_freq      High-pass edge in Hz.
     * @param[in] h_freq      Low-pass edge in Hz.
     * @param[in] measure     "zscore" or "correlation" (method "correlation").
     *
     * @return The components and the scores, or why there are none.
     *
     * @since 3.0.0
     */
    Expected<ICABads> find_bads_ecg(const Info& raw_info,
                                    const Eigen::MatrixXd& data,
                                    const std::string& ch_name = {},
                                    double threshold = -1.0,
                                    const std::string& score_method = "ctps",
                                    double l_freq = 8.0,
                                    double h_freq = 16.0,
                                    const std::string& measure = "zscore");

    //=========================================================================================================
    /**
     * The "auto" threshold of find_bads_ecg's ctps: the largest normalized Kuiper index across time, 0.3 whatever the
     * sampling frequency and the number of heart beats, as mne.preprocessing.ICA.find_bads_ecg since MNE-Python 1.13.
     * @since 3.0.0
     */
    static constexpr double CTPS_AUTO_THRESHOLD = 0.3;

    //=========================================================================================================
    // Results of the fit

    Eigen::MatrixXd matMixing;   /**< Mixing matrix A  (n_channels x n_components). Column k is the spatial pattern of component k. */
    Eigen::MatrixXd matUnmixing; /**< Unmixing matrix W (n_components x n_channels). Row k is the spatial filter of component k. */
    Eigen::MatrixXd matSources;  /**< Source time series S (n_components x n_samples). */
    Eigen::VectorXd vecMean;     /**< Per-channel mean removed during centering (n_channels). */
    int nIterations = 0;         /**< Iterations of Extended Infomax; 0 for the other methods. */
    bool bConverged = false;     /**< True if all components converged within the iteration limit. */

    //=========================================================================================================
    // Results of fit(), as the attributes of mne.preprocessing.ICA (since 3.0.0)

    std::string method;                             /**< "fastica" or "infomax". */
    Info info;                                      /**< The measurement info of the fitted channels; ch_names are ica.ch_names. */
    Eigen::VectorXd pre_whitener;                   /**< pre_whitener_: the scale of every fitted channel (the standard deviation of its type). */
    Eigen::VectorXd pca_mean;                       /**< pca_mean_: the mean of the pre-whitened channels. */
    Eigen::MatrixXd pca_components;                 /**< pca_components_: the PCA components, one per row. */
    Eigen::VectorXd pca_explained_variance;         /**< pca_explained_variance_. */
    Eigen::MatrixXd unmixing_matrix;                /**< unmixing_matrix_: from the PCA to the ICA space (n_components x n_components). */
    Eigen::MatrixXd mixing_matrix;                  /**< mixing_matrix_: its pseudo-inverse. */
    int n_components = 0;                           /**< n_components_. */
    int n_iter = 0;                                 /**< n_iter_. */
    int n_samples = 0;                              /**< n_samples_. */
    std::vector<int> exclude;                       /**< The components apply() removes by default. */
    std::map<std::string, std::vector<int>> labels; /**< labels_: the components find_bads_eog and find_bads_ecg found. */

private:
    /** The pre-whitened data of the fitted channels (rows of raw_info picked by name), or why a channel is missing. */
    [[nodiscard]] Expected<Eigen::MatrixXd> fitted_data(const Info& raw_info, const Eigen::MatrixXd& data) const;

    /** Sources of the fitted channels' data, as ICA._transform. */
    [[nodiscard]] Eigen::MatrixXd transform(const Eigen::MatrixXd& fittedData) const;

    /** The data of the fitted channels with the kept components, as ICA._pick_sources. */
    [[nodiscard]] Eigen::MatrixXd pick_sources(const Eigen::MatrixXd& fittedData, const std::vector<int>& keep, int n_pca_components) const;

    /** Correlates the sources with each target as ICA._find_bads_ch and labels the outliers. */
    Expected<ICABads> find_bads_channels(const Info& raw_info,
                                         const Eigen::MatrixXd& data,
                                         const std::vector<Eigen::RowVectorXd>& targets,
                                         const std::vector<std::string>& target_names,
                                         double threshold,
                                         double l_freq,
                                         double h_freq,
                                         const std::string& prefix,
                                         const std::string& measure);

    //=========================================================================================================
    /**
     * Center and whiten matCentered using eigendecomposition of the sample covariance.
     * Sets matWhitening (n_comp x n_ch) and matDewhitening (n_ch x n_comp).
     *
     * @param[in]  matCentered      Mean-centered data (n_channels x n_samples).
     * @param[in]  nComponents      Number of principal components to retain.
     * @param[out] matWhitening     Whitening matrix.
     * @param[out] matDewhitening   Dewhitening (pseudo-inverse of whitening) matrix.
     *
     * @return Whitened data (n_components x n_samples).
     */
    static Eigen::MatrixXd whiten(const Eigen::MatrixXd& matCentered,
                                  int nComponents,
                                  Eigen::MatrixXd& matWhitening,
                                  Eigen::MatrixXd& matDewhitening);
};

//=============================================================================================================
/**
 * Finds the heart beats in an ICA source as mne.preprocessing.ica_find_ecg_events(raw, ecg_source, l_freq,
 * h_freq): the QRS detector of find_ecg_events on the source band-passed @p l_freq - @p h_freq.
 *
 * @param[in] sfreq        Sampling frequency in Hz.
 * @param[in] first_samp   The first sample of the source in the recording.
 * @param[in] ecg_source   The source.
 * @param[in] l_freq       High-pass edge in Hz.
 * @param[in] h_freq       Low-pass edge in Hz.
 *
 * @return The samples of the heart beats in the recording (with @p first_samp).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::vector<int> ica_find_ecg_events(double sfreq, int first_samp, const Eigen::RowVectorXd& ecg_source, double l_freq = 5.0, double h_freq = 35.0);

//=============================================================================================================
/**
 * Finds the eye blinks in an ICA source as mne.preprocessing.ica_find_eog_events(raw, eog_source, l_freq, h_freq):
 * the peaks of the source band-passed @p l_freq - @p h_freq, as find_eog_events.
 *
 * @param[in] sfreq        Sampling frequency in Hz.
 * @param[in] first_samp   The first sample of the source in the recording.
 * @param[in] eog_source   The source.
 * @param[in] l_freq       High-pass edge in Hz.
 * @param[in] h_freq       Low-pass edge in Hz.
 *
 * @return The samples of the blinks in the recording (with @p first_samp).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::vector<int> ica_find_eog_events(double sfreq, int first_samp, const Eigen::RowVectorXd& eog_source, double l_freq = 1.0, double h_freq = 10.0);

} // namespace mne

#endif // ICA_DSP_H
