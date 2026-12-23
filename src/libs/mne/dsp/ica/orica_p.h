//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     orica_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private, sample-wise online recursive independent component analysis.
 */

#ifndef DSP_ORICA_P_H
#define DSP_ORICA_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>
#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <memory>
#include <span>

namespace mne::detail
{

/**
 * Square ORICA for centred, roughly unit-scale observations of super-Gaussian sources. Supply independent
 * channel dimensions (reduce rank beforehand). Outputs all components, with arbitrary signs and order;
 * neither labels nor removes artifacts.
 *
 * Control thread: construct, train with process() and call setFrozen(true) before handing the instance to
 * the callback. Adaptation allocates and runs a dense eigendecomposition. On the real-time thread use only
 * processFrozen(). Stop the callback before resuming training, resetting or destroying this instance. Even
 * frozen calls share scratch buffers: one caller at a time.
 *
 * Hsu et al., IEEE Trans. Neural Syst. Rehabil. Eng. 24 (2016), 309–319, doi:10.1109/TNSRE.2015.2508759,
 * equations (1), (4), (5), (7), section II-B.3. Both recursions use the same pre-update sample and
 * lambda(n) = 1 / (20 channels n^0.25), n starting at one. The initial rate scales down with channel count
 * because the inner products in the denominators grow with dimension.
 * @since 3.0.0
 */
class DSPSHARED_EXPORT ORICA
{
public:
    /** Prepare for 2–64 channels. Other extents disable processing. @since 3.0.0 */
    explicit ORICA(std::size_t channels);
    ~ORICA();

    /** Restore identity whitening and weights, restart annealing and resume learning. @since 3.0.0 */
    void reset();

    /** Pause or resume both recursions and their shared annealing clock. @since 3.0.0 */
    void setFrozen(bool frozen);

    /**
     * Control only: return W M x for one sample in channel order, then learn from it unless frozen. The
     * returned span is valid until the next call or reset. A wrong extent, non-finite value or unstable
     * update returns an empty span without advancing either matrix or the clock.
     * @since 3.0.0
     */
    [[nodiscard]] std::span<const double> process(std::span<const double> sample);

    /**
     * Allocation-free callback: return W M x without learning, or an empty span if not frozen, the extent
     * is wrong or the input or output is non-finite. Consume the result before the next call or reset.
     * @since 3.0.0
     */
    [[nodiscard]] std::span<const double> processFrozen(std::span<const double> sample) noexcept MNE_NONBLOCKING;

private:
    struct State;
    std::unique_ptr<State> m_pState;
    bool m_bFrozen{false};
};

} // namespace mne::detail

#endif // DSP_ORICA_P_H
