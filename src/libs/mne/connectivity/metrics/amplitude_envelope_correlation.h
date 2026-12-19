//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     amplitude_envelope_correlation.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    AmplitudeEnvelopeCorrelation — Amplitude Envelope Correlation connectivity metric.
 *
 * Implements both standard AEC and orthogonalized AEC (AEC-c / corrected) as described in:
 *   Brookes et al. (2012) NeuroImage 62(3):2271-2280.
 *   Hipp et al. (2012) Nature Neuroscience 15:884–890.
 */

#ifndef CONNECTIVITY_AMPLITUDE_ENVELOPE_CORRELATION_H
#define CONNECTIVITY_AMPLITUDE_ENVELOPE_CORRELATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/connectivity/connectivity_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Amplitude Envelope Correlation connectivity.
 *
 * @snippet ex_dsp_analysis/main.cpp amplitude_envelope_correlation_compute
 */
class CONNECTIVITYSHARED_EXPORT AmplitudeEnvelopeCorrelation
{
public:
    //=========================================================================================================
    /**
     * Compute AEC between all pairs of signals.
     *
     * Steps: Hilbert envelope → Pearson correlation of envelopes.
     *
     * @param[in] matData  Bandpassed data (n_signals x n_samples).
     *
     * @return Symmetric connectivity matrix (n_signals x n_signals) with values in [-1, 1].
     */
    static Eigen::MatrixXd compute(const Eigen::MatrixXd& matData);

    //=========================================================================================================
    /**
     * Compute orthogonalized AEC (corrected for volume conduction / source leakage).
     *
     * For each pair (i, j): orthogonalize j w.r.t. i, compute envelope correlation,
     * then symmetrise by averaging AEC(i→j) and AEC(j→i).
     *
     * @param[in] matData  Bandpassed data (n_signals x n_samples).
     *
     * @return Symmetric connectivity matrix (n_signals x n_signals) with values in [0, 1].
     */
    static Eigen::MatrixXd computeOrthogonalized(const Eigen::MatrixXd& matData);

    //=========================================================================================================
    /**
     * The envelope correlation of one epoch as mne_connectivity.envelope_correlation(epoch[None], orthogonalize,
     * log, absolute).get_data("dense")[..., 0] (Hipp et al. 2012; Khan et al. 2018): the analytic signal of every row
     * (scipy.signal.hilbert zero padded to mne.filter.next_fast_len samples), its magnitude the envelope, squared and
     * logged with @p log. With @p orthogonalize ("pairwise") the envelope of row i orthogonalised to row k,
     * |Im(z_i conj(z_k) / |z_k|)|, is correlated with the envelope of row k; the matrix is made symmetric, (C + C^T)
     * / 2, after the absolute values with @p absolute, and its diagonal is 0. Without, the Pearson correlation of the
     * envelopes, signed, its diagonal 1.
     *
     * @param[in] epoch           Band-passed data of one epoch (n_signals x n_samples).
     * @param[in] orthogonalize   Pairwise orthogonalisation (MNE-Python's "pairwise"), else none (False).
     * @param[in] log             Whether the envelopes are squared and logged first.
     * @param[in] absolute        Whether the orthogonalised correlations are made absolute before symmetrising.
     *
     * @return n_signals x n_signals.
     *
     * @since 3.0.0
     */
    static Eigen::MatrixXd envelopeCorrelation(const Eigen::MatrixXd& epoch, bool orthogonalize = true, bool log = false, bool absolute = true);

    //=========================================================================================================
    /**
     * The envelope correlation of epochs as mne_connectivity.envelope_correlation(epochs, orthogonalize, log,
     * absolute).combine("mean"): envelopeCorrelation() of each epoch, averaged over them.
     *
     * @param[in] epochs          Band-passed epochs, each n_signals x n_samples.
     * @param[in] orthogonalize   Pairwise orthogonalisation, else none.
     * @param[in] log             Whether the envelopes are squared and logged first.
     * @param[in] absolute        Whether the orthogonalised correlations are made absolute before symmetrising.
     *
     * @return n_signals x n_signals; empty without epochs or when they differ in signals.
     *
     * @since 3.0.0
     */
    static Eigen::MatrixXd envelopeCorrelation(const std::vector<Eigen::MatrixXd>& epochs, bool orthogonalize = true, bool log = false, bool absolute = true);

    //=========================================================================================================
    /**
     * Compute the analytic signal envelope via Hilbert transform (using FFT), like
     * @c numpy.abs(scipy.signal.hilbert(signal, N=nFft)[:n_samples]).
     *
     * @param[in] signal  Real-valued signal (n_samples).
     * @param[in] nFft    FFT length (zero padding), at least n_samples; 0 for n_samples.
     *
     * @return Envelope (n_samples) — absolute value of analytic signal.
     */
    static Eigen::VectorXd hilbertEnvelope(const Eigen::VectorXd& signal, int nFft = 0);

    //=========================================================================================================
    /**
     * Pearson correlation between two vectors.
     *
     * @param[in] a  First vector.
     * @param[in] b  Second vector (same length).
     *
     * @return Correlation coefficient in [-1, 1].
     */
    static double pearsonCorrelation(const Eigen::VectorXd& a, const Eigen::VectorXd& b);

private:
    AmplitudeEnvelopeCorrelation() = delete;
};

} // namespace mne

#endif // CONNECTIVITY_AMPLITUDE_ENVELOPE_CORRELATION_H
