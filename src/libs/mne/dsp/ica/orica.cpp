//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     orica.cpp
 * @author   MNE-CPP Authors <info@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Online RLS whitening and recursive ICA with symmetric orthogonalization.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "orica_p.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <limits>

namespace mne::detail
{

struct ORICA::State
{
    Eigen::MatrixXd whitening;
    Eigen::MatrixXd weights;
    Eigen::VectorXd whitened;
    Eigen::VectorXd sources;
    std::uint64_t updates{0};

    explicit State(Eigen::Index channels)
    : whitening(Eigen::MatrixXd::Identity(channels, channels))
    , weights(whitening)
    , whitened(channels)
    , sources(channels)
    {
    }

    bool update()
    {
        using Eigen::MatrixXd;
        using Eigen::VectorXd;
        const auto& v = whitened;

        // Hsu et al. (2016), Eq. 7 and II-B.3. A non-positive Eq. 4 denominator crosses a pole.
        const double lambda = 1.0 / (20.0 * static_cast<double>(v.size()) * std::pow(static_cast<double>(updates) + 1.0, 0.25));
        const double decay = 1.0 - lambda;
        const VectorXd score = -2.0 * sources.array().tanh();
        const double denominator = decay + lambda * score.dot(sources);
        if (!(denominator > std::sqrt(std::numeric_limits<double>::epsilon()))) {
            return false;
        }

        // Eqs. 1 and 4: factor out 1/(1-lambda) and evaluate both rank-one corrections on the old state.
        const double scale = lambda / (decay + lambda * v.squaredNorm());
        MatrixXd nextWhitening = (whitening - scale * v * (v.transpose() * whitening)) / decay;
        const MatrixXd raw = (weights - (lambda / denominator) * sources * (score.transpose() * weights)) / decay;
        const MatrixXd gram = raw * raw.transpose();
        if (!nextWhitening.allFinite() || !gram.allFinite()) {
            return false;
        }

        // Eq. 5: (raw raw^T)^(-1/2) raw. Do not commit a partially learned or singular update.
        const Eigen::SelfAdjointEigenSolver<MatrixXd> solver(gram);
        if (solver.info() != Eigen::Success || solver.eigenvalues().minCoeff() <= std::numeric_limits<double>::epsilon() * solver.eigenvalues().maxCoeff()) {
            return false;
        }
        MatrixXd nextWeights = solver.operatorInverseSqrt() * raw;
        if (!nextWeights.allFinite()) {
            return false;
        }
        whitening.swap(nextWhitening);
        weights.swap(nextWeights);
        ++updates;
        return true;
    }
};

//=============================================================================================================

ORICA::ORICA(std::size_t channels)
{
    if (channels >= 2 && channels <= 64) {
        m_pState = std::make_unique<State>(static_cast<Eigen::Index>(channels));
    }
}

ORICA::~ORICA() = default;

//=============================================================================================================

void ORICA::reset()
{
    if (m_pState) {
        m_pState->whitening.setIdentity();
        m_pState->weights.setIdentity();
        m_pState->updates = 0;
    }
    m_bFrozen = false;
}

//=============================================================================================================

void ORICA::setFrozen(bool frozen)
{
    m_bFrozen = frozen;
}

//=============================================================================================================

std::span<const double> ORICA::process(std::span<const double> sample)
{
    if (!m_pState || sample.size() != static_cast<std::size_t>(m_pState->sources.size())) {
        return {};
    }
    const Eigen::Map<const Eigen::VectorXd> x(sample.data(), m_pState->sources.size());
    if (!x.allFinite()) {
        return {};
    }
    m_pState->whitened.noalias() = m_pState->whitening * x;
    m_pState->sources.noalias() = m_pState->weights * m_pState->whitened;
    if (!m_pState->sources.allFinite() || (!m_bFrozen && !m_pState->update())) {
        return {};
    }
    return {m_pState->sources.data(), sample.size()};
}

} // namespace mne::detail
