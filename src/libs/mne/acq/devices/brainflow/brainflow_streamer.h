//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brainflow_streamer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrainFlowStreamer: sends samples in the layout of a BrainFlow board to a UDP address, as BrainFlow's streamer.
 */

#ifndef ACQ_DEVICES_BRAINFLOW_STREAMER_H
#define ACQ_DEVICES_BRAINFLOW_STREAMER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq_global.h>
#include <mne/acq/stream_error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

ACQ_STD_MEMBERS_BEGIN

//=============================================================================================================
/**
 * Sends samples to a UDP address as BrainFlow's streamer does (BoardShim.add_streamer with streaming_board://):
 * datagrams of batch() samples in the layout of a BrainFlow board, rows() doubles per sample in the sender's byte
 * order. BrainFlow's STREAMING_BOARD receives them, and so does streaming_board:// of AcquisitionDevice. The EEG
 * rows get the values given, in BrainFlow's units (microvolts), the package row counts the samples modulo 256, the
 * marker and timestamp rows get theirs and the other rows are zero. mne_acq --brainflow-multicast publishes any
 * device with it.
 *
 * @snippet ex_acq_devices/main.cpp brainflow_streamer_usage
 *
 * @since 3.0.0
 */
class ACQSHARED_EXPORT BrainFlowStreamer
{
public:
    /**
     * Looks up the layout of @p board and opens a socket to send from.
     *
     * @param[in] board     A BrainFlow board id or name, e.g. "-1" or "synthetic"; boards outside the table of
     *                      MNE-CPP (synthetic, cyton, ganglion, cytondaisy) need BrainFlow installed.
     * @param[in] address   Destination: a multicast group as BrainFlow's STREAMING_BOARD reads it, or a host.
     * @param[in] port      Destination port.
     * @param[in] batch     Samples per datagram; BrainFlow's receiver expects BRAINFLOW_BATCH_SIZE (default 3).
     *
     * @return The streamer, InvalidParameter for a board without a layout, or DeviceIo if no socket opens.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static StreamExpected<BrainFlowStreamer> open(std::string_view board, std::string address, std::uint16_t port,
                                                                std::size_t batch = 3);

    BrainFlowStreamer(BrainFlowStreamer&& other) noexcept;
    BrainFlowStreamer& operator=(BrainFlowStreamer&& other) noexcept;
    BrainFlowStreamer(const BrainFlowStreamer&) = delete;
    BrainFlowStreamer& operator=(const BrainFlowStreamer&) = delete;
    ~BrainFlowStreamer();

    /**
     * Adds a sample and sends the datagram once it holds batch() samples.
     *
     * @param[in] eeg         Values of the first EEG rows, in BrainFlow's units (microvolts); rows beyond them stay zero.
     * @param[in] marker      Marker of the sample, 0 for none.
     * @param[in] timestamp   Seconds since 1970.
     *
     * @return Success, or DeviceIo naming the socket's error.
     *
     * @since 3.0.0
     */
    StreamError push(std::span<const double> eeg, double marker, double timestamp);

    /** @return BrainFlow's id of the board. @since 3.0.0 */
    [[nodiscard]] int board_id() const noexcept;

    /** @return BrainFlow's name of the board, e.g. "Synthetic". @since 3.0.0 */
    [[nodiscard]] const std::string& board_name() const noexcept;

    /** @return Sampling rate of the board in Hz. @since 3.0.0 */
    [[nodiscard]] double sampling_rate() const noexcept;

    /** @return Doubles per sample (BrainFlow's num_rows). @since 3.0.0 */
    [[nodiscard]] std::size_t rows() const noexcept;

    /** @return Samples per datagram. @since 3.0.0 */
    [[nodiscard]] std::size_t batch() const noexcept;

    /** @return Rows of the EEG channels, in the order push() fills them. @since 3.0.0 */
    [[nodiscard]] std::span<const int> eeg_rows() const noexcept;

    /** @return Row of the package counter, -1 if the board has none. @since 3.0.0 */
    [[nodiscard]] int package_row() const noexcept;

    /** @return Row of the timestamp, -1 if the board has none. @since 3.0.0 */
    [[nodiscard]] int timestamp_row() const noexcept;

    /** @return Row of the marker, -1 if the board has none. @since 3.0.0 */
    [[nodiscard]] int marker_row() const noexcept;

private:
    struct State;

    explicit BrainFlowStreamer(std::unique_ptr<State> state) noexcept;

    std::unique_ptr<State> m_state;
};

ACQ_STD_MEMBERS_END

} // namespace mne

#endif // ACQ_DEVICES_BRAINFLOW_STREAMER_H
