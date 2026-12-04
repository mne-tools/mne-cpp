//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     head_position_stream.h
 * @author   Chiran Doshi <chiran.doshi@childrens.harvard.edu>;
 *           Limin Sun <limin.sun@childrens.harvard.edu>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     March, 2015
 * @brief    Continuous head position tracking from the HPI coil signals of streaming MEG data.
 *
 * HeadPositionStream fits the HPI coils of @ref mne::HPIFit over a window of the newest samples each time a hop of
 * new samples has arrived, so the head position is current to within one hop rather than one window. Each
 * fit starts from the last accepted head position; a fit whose mean coil error exceeds the limit is
 * reported but neither moves the head position nor seeds the next fit. It is synchronous: call it from
 * whichever thread receives the data.
 */

#ifndef ENGINE_HEAD_POSITION_STREAM_H
#define ENGINE_HEAD_POSITION_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/core/transform.h>
#include <mne/core/info.h>
#include <mne/inv/hpi/hpi_data_updater.h>
#include <mne/inv/hpi/hpi_fit.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <optional>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Head position of a streaming MEG recording, fitted from its HPI coils over a sliding window.
 *
 * @snippet ex_engine_streams/main.cpp rt_hpi_usage
 */
class ENGINESHARED_EXPORT HeadPositionStream : public Node
{
public:
    /** @brief Coil frequencies and the sliding window. */
    struct Settings
    {
        std::vector<int> coil_frequencies; /**< HPI coil frequencies in Hz, in the order of the digitized coils. */
        int window = 1000;                 /**< Samples per fit. */
        int hop = 200;                     /**< New samples between fits; at most the window. */
        double max_error = 0.01;           /**< Mean coil error in m up to which a fit is accepted. */
    };

    //=========================================================================================================
    /**
     * @param[in] info       Measurement info with the MEG channels, the digitized HPI coils and the initial
     *                       device to head transformation.
     * @param[in] settings   Coil frequencies and the sliding window.
     */
    HeadPositionStream(std::shared_ptr<Info> info, Settings settings);

    //=========================================================================================================
    /**
     * Adds a block of data and fits the newest window once a hop of new samples has arrived.
     *
     * @param[in] data   All channels of the measurement info by samples.
     *
     * @return The fit of the newest window, accepted or not, if one was due; none if fewer than three coil
     *         frequencies are set or the data has another channel count.
     */
    [[nodiscard]] std::optional<HPIFit> update(const Eigen::MatrixXd& data);

    //=========================================================================================================
    /**
     * @param[in] fit   A fit returned by update().
     *
     * @return Whether the fit was accepted as the new head position.
     */
    [[nodiscard]] bool accepted(const HPIFit& fit) const;

    //=========================================================================================================
    /**
     * @param[in] maxError   Mean coil error in m up to which a fit is accepted.
     */
    void set_max_error(double maxError);

    //=========================================================================================================
    /**
     * @return The device to head transformation of the last accepted fit, or the initial one.
     */
    [[nodiscard]] const Transform& head_transform() const;

    //=========================================================================================================
    /**
     * @param[in] projectors   SSP and compensation projectors, all channels by all channels; identity by default.
     */
    void set_projectors(Eigen::MatrixXd projectors);

    //=========================================================================================================
    /**
     * @param[in] frequencies   HPI coil frequencies in Hz.
     */
    void set_coil_frequencies(std::vector<int> frequencies);

    //=========================================================================================================
    /**
     * @return The coil frequencies, reordered to the digitized coils after order_coil_frequencies().
     */
    [[nodiscard]] const std::vector<int>& coil_frequencies() const;

    //=========================================================================================================
    /**
     * Assigns the coil frequencies to the digitized coils on the next fit.
     */
    void order_coil_frequencies();

    //=========================================================================================================
    /**
     * Takes over changed bad channels of the measurement info.
     *
     * @param[in] info   Measurement info of the data.
     */
    void set_info(std::shared_ptr<Info> info);

    //=========================================================================================================
    /**
     * @param[in] window   Samples per fit.
     * @param[in] hop      New samples between fits; at most the window.
     */
    void set_window(int window, int hop);

    //=========================================================================================================
    /**
     * Forgets the buffered samples and starts the next fit without a head position.
     */
    void reset() noexcept override;

    /**
     * @return Type "head_position_stream", input "in", no output; not allocation-free: the iterative coil fit
     *         allocates (it moves to an asynchronous side branch, T14.4b).
     * @since 3.0.0
     */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Checks that the input has the channels of the measurement info.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch (not one input, another channel count).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Adds the block with update(); the head position is read with head_transform().
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch / Failed.
     *
     * @since 3.0.0
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

private:
    //=========================================================================================================
    /**
     * Adds the block with update(), in a RealtimeExemption: a due fit allocates.
     *
     * @param[in] block   All channels of the measurement info.
     *
     * @return Nothing, or Failed.
     */
    BlockResult add_block(const BlockView& block) noexcept MNE_NONBLOCKING;

    std::shared_ptr<Info> m_info; /**< Measurement info of the data. */
    Settings m_settings;          /**< Coil frequencies and the sliding window. */
    HPIDataUpdater m_updater;     /**< Channel selection, projectors and digitized coils. */
    Eigen::MatrixXd m_projectors; /**< SSP and compensation projectors. */
    Eigen::MatrixXd m_ring;       /**< The newest samples, written cyclically. */
    Eigen::Index m_next = 0;      /**< Column of the ring the next sample goes to. */
    Eigen::Index m_filled = 0;    /**< Samples in the ring. */
    Eigen::Index m_sinceFit = 0;  /**< Samples since the last fit. */
    bool m_order = false;         /**< Whether the next fit orders the coil frequencies. */
    HPIFit m_last;                /**< Last accepted fit, the start of the next one. */
    Transform m_initial;          /**< Device to head transformation of the measurement info. */
    bool m_fitReset = false;      /**< reset() ran: the next fit starts from the sensors alone. */
};

} // namespace mne

#endif // ENGINE_HEAD_POSITION_STREAM_H
