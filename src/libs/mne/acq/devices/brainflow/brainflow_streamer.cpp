//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brainflow_streamer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrainFlowStreamer class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brainflow_streamer.h"

#include "brainflow_stream.h"
#include <mne/network/udp_socket.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct BrainFlowStreamer::State
{
    mne::UDPSocket socket;
    std::string address;
    std::uint16_t port = 0;
    int board = 0;
    std::string name;
    double sfreq = 0.0;
    std::size_t rows = 0;
    std::size_t batch = 0;
    std::vector<int> eeg_rows;
    int package_row = -1;
    int timestamp_row = -1;
    int marker_row = -1;
    std::uint64_t sample = 0;
    std::vector<double> datagram;
};

//=============================================================================================================

namespace
{

int row_of(const detail::BrainFlowDescription& description, std::string_view role)
{
    const std::span<const int> rows = description.role(role);
    return rows.empty() ? -1 : rows.front();
}

} // namespace

//=============================================================================================================

StreamExpected<BrainFlowStreamer> BrainFlowStreamer::open(std::string_view board, std::string address, std::uint16_t port, std::size_t batch)
{
    auto layout = detail::brainflow_board(board);
    if (!layout) {
        return layout.error();
    }
    const auto& [id, description] = *layout;
    if (description.rows == 0) {
        return StreamError(StreamErrorCode::InvalidParameter, std::format("BrainFlow board {} describes no rows", id));
    }
    auto socket = mne::UDPSocket::bind("0.0.0.0", 0);
    if (!socket) {
        return StreamError(StreamErrorCode::DeviceIo, "cannot open a UDP socket: " + socket.error().message());
    }
    auto state = std::make_unique<State>();
    state->socket = std::move(*socket);
    state->address = std::move(address);
    state->port = port;
    state->board = id;
    state->name = description.name;
    state->sfreq = static_cast<double>(description.sampling_rate);
    state->rows = description.rows;
    state->batch = std::max<std::size_t>(batch, 1);
    const std::span<const int> eeg = description.role("eeg_channels");
    state->eeg_rows.assign(eeg.begin(), eeg.end());
    state->package_row = row_of(description, "package_num_channel");
    state->timestamp_row = row_of(description, "timestamp_channel");
    state->marker_row = row_of(description, "marker_channel");
    state->datagram.reserve(state->batch * state->rows);
    return BrainFlowStreamer(std::move(state));
}

//=============================================================================================================

BrainFlowStreamer::BrainFlowStreamer(std::unique_ptr<State> state) noexcept
: m_state(std::move(state))
{
}

BrainFlowStreamer::BrainFlowStreamer(BrainFlowStreamer&& other) noexcept = default;

BrainFlowStreamer& BrainFlowStreamer::operator=(BrainFlowStreamer&& other) noexcept = default;

BrainFlowStreamer::~BrainFlowStreamer() = default;

//=============================================================================================================

StreamError BrainFlowStreamer::push(std::span<const double> eeg, double marker, double timestamp)
{
    State& s = *m_state;
    const std::size_t at = s.datagram.size();
    s.datagram.resize(at + s.rows, 0.0);
    double* row = s.datagram.data() + at;
    for (std::size_t c = 0; c < std::min(eeg.size(), s.eeg_rows.size()); ++c) {
        row[s.eeg_rows[c]] = eeg[c];
    }
    if (s.package_row >= 0) {
        row[s.package_row] = static_cast<double>(s.sample % 256);
    }
    if (s.timestamp_row >= 0) {
        row[s.timestamp_row] = timestamp;
    }
    if (s.marker_row >= 0) {
        row[s.marker_row] = marker;
    }
    ++s.sample;
    if (s.datagram.size() < s.batch * s.rows) {
        return {};
    }
    const std::error_code error = s.socket.send_to(std::as_bytes(std::span(s.datagram)), s.address, s.port);
    s.datagram.clear();
    if (error) {
        return {StreamErrorCode::DeviceIo, std::format("cannot send to {}:{}: {}", s.address, s.port, error.message())};
    }
    return {};
}

//=============================================================================================================

int BrainFlowStreamer::board_id() const noexcept
{
    return m_state->board;
}

const std::string& BrainFlowStreamer::board_name() const noexcept
{
    return m_state->name;
}

double BrainFlowStreamer::sampling_rate() const noexcept
{
    return m_state->sfreq;
}

std::size_t BrainFlowStreamer::rows() const noexcept
{
    return m_state->rows;
}

std::size_t BrainFlowStreamer::batch() const noexcept
{
    return m_state->batch;
}

std::span<const int> BrainFlowStreamer::eeg_rows() const noexcept
{
    return m_state->eeg_rows;
}

int BrainFlowStreamer::package_row() const noexcept
{
    return m_state->package_row;
}

int BrainFlowStreamer::timestamp_row() const noexcept
{
    return m_state->timestamp_row;
}

int BrainFlowStreamer::marker_row() const noexcept
{
    return m_state->marker_row;
}
