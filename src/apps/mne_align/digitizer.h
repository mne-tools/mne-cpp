//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitizer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November, 2026
 * @brief    The Polhemus digitizer of MNE Align: a polhemus:// stream delivered to callbacks.
 */

#ifndef MNEALIGN_DIGITIZER_H
#define MNEALIGN_DIGITIZER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acquisition_device.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <functional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE MNEALIGN
//=============================================================================================================

namespace MNEALIGN
{

//=============================================================================================================
/**
 * Reads a Polhemus Fastrak or its simulator through polhemus://, in standard C++: the owner calls poll()
 * regularly (MNE Align every pollInterval on its event loop) and receives the poses through a Listener.
 */
class Digitizer
{
public:
    /**
     * The events of the digitizer; empty callbacks are skipped. Positions are x, y, z in metres in the
     * transmitter frame, orientations unit quaternions w, x, y, z.
     */
    struct Listener
    {
        std::function<void(int station, const std::array<float, 3>& position, const std::array<float, 4>& orientation)> pointReceived;    /**< The pose of a station. */
        std::function<void(int station, const std::array<float, 3>& position, const std::array<float, 4>& orientation)> penButtonPressed; /**< The stylus button was pressed while the station was at this pose (sent for every station). */
        std::function<void(bool isConnected)> connectedChanged;                                                                           /**< Opened or closed. */
        std::function<void(const std::string& message)> errorOccurred;                                                                    /**< An error, e.g. why open() failed. */
    };

    /** How often the owner calls poll(). */
    static constexpr std::chrono::milliseconds pollInterval{15};

    Digitizer() = default;
    ~Digitizer();

    Digitizer(const Digitizer&) = delete;
    Digitizer& operator=(const Digitizer&) = delete;

    /**
     * @param[in] listener   The callbacks for the events of the digitizer.
     */
    void setListener(Listener listener);

    //=========================================================================================================
    /**
     * Opens the digitizer with stylus (1) and tracker (2) and starts its output.
     *
     * @param[in] port   Serial port of a Fastrak; empty for the simulator.
     *
     * @return Whether the digitizer is streaming; the errorOccurred callback tells why not.
     */
    bool open(const std::string& port);

    /** Stops and closes the digitizer. */
    void close();

    /** @return Whether the digitizer is open. */
    bool isConnected() const;

    /** @return The digitizer, e.g. "Polhemus Fastrak on /dev/cu.usbserial-1". */
    std::string description() const;

    /** @return The serial ports of this machine, USB-serial adapters first. */
    static std::vector<std::string> availablePorts();

    /** Delivers the poses and button presses received since the last call; closes the digitizer on an error. */
    void poll();

private:
    mne::AcquisitionDevice m_device;
    mne::StreamReader m_reader;
    std::vector<float> m_frames; // decoded frames, one column per update
    std::string m_description;
    Listener m_listener;
    bool m_connected = false;
};

} // namespace MNEALIGN

#endif // MNEALIGN_DIGITIZER_H
