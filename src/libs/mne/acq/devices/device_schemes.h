//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     device_schemes.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Sources for vendor EEG amplifiers, each with a simulator of its wire format.
 *
 * Each amplifier is a URI scheme of DeviceRegistry. The streams carry the amplifier's own sample format
 * (BrainAmp: 16-bit channels in steps of the chosen resolution, then the marker word, at 5 kHz; TMSi: a 32-bit
 * integer per channel with the SDK's gain, offset and exponent; g.USBamp: a float per channel in microvolts; eego: a double per channel in volts), so readers
 * see exactly what the driver delivers. simulate=1 replaces the vendor driver with a simulator that digitises
 * a synthetic:// session in that format, which runs on every platform and needs no hardware; seed, realtime
 * and duration work as for synthetic://. The real driver interfaces are Windows-only: BrainAmp's is compiled when
 * the vendor's SDK header is found (CMake variable MNE_BRAINAMP_SDK_DIR), TMSi's and g.USBamp's load the vendor's
 * system DLL at run time, eego's loads the eego SDK library on Windows and Linux. Without them, opening without
 * simulate=1 fails with BackendUnavailable.
 *
 * @code
 * mne::register_brainamp_scheme(); // once, before the first brainamp:// URI is opened
 * auto device = mne::AcquisitionDevice::open("brainamp://?simulate=1&channels=32");
 * @endcode
 */

#ifndef ACQ_DEVICE_SCHEMES_H
#define ACQ_DEVICE_SCHEMES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq_global.h>
#include "../stream_error.h"

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/**
 * Registers the brainamp:// scheme (Brain Products BrainAmp) with DeviceRegistry::instance(). A program that
 * opens brainamp:// URIs calls this once before; loading the library registers nothing, so a static link keeps
 * only the backends a program registers. Thread-safe; later calls return the first result.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_brainamp_scheme();

/**
 * Registers the tmsi:// scheme (TMSi Refa and Porti) with DeviceRegistry::instance(), as
 * register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_tmsi_scheme();

/**
 * Registers the gusbamp:// scheme (g.tec g.USBamp, up to four synchronised) with DeviceRegistry::instance(), as
 * register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_gusbamp_scheme();

/**
 * Registers the eego:// scheme (ANT Neuro eego) with DeviceRegistry::instance(), as register_brainamp_scheme() does
 * for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_eego_scheme();

/**
 * Registers the neuromag:// scheme (the data acquisition of Neuromag/MEGIN MEG systems) with
 * DeviceRegistry::instance(), as register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_neuromag_scheme();

/**
 * Registers the polhemus:// scheme (Polhemus Fastrak and FastSCAN digitizers on a serial port) with
 * DeviceRegistry::instance(), as register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_polhemus_scheme();

/**
 * Registers the ftbuffer:// scheme (a FieldTrip buffer server, e.g. filled by neuromag2ft) with
 * DeviceRegistry::instance(), as register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_ftbuffer_scheme();

/**
 * Registers the rtserver:// scheme (the active connector of an mne_rt_server) with DeviceRegistry::instance(),
 * as register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_rtserver_scheme();

/**
 * Registers the natus:// scheme (a Natus Quantum amplifier through the datagrams of its streaming machine) with
 * DeviceRegistry::instance(), as register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_natus_scheme();

/**
 * Registers the babymeg:// scheme (the acquisition server of a BabyMEG system) with DeviceRegistry::instance(), as
 * register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_babymeg_scheme();

/**
 * Registers the brainflow:// scheme (any board BrainFlow supports, through BrainFlow's library loaded at run time)
 * with DeviceRegistry::instance(), as register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_brainflow_scheme();

/**
 * Registers the streaming_board:// scheme (what a BrainFlow session streams with add_streamer, received without
 * BrainFlow) with DeviceRegistry::instance(), as register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_streaming_board_scheme();

/**
 * Registers the brainflow_file:// scheme (a file BrainFlow wrote, replayed without BrainFlow) with
 * DeviceRegistry::instance(), as register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 */
ACQSHARED_EXPORT StreamError register_brainflow_file_scheme();

/**
 * Registers the simulated-audio:// scheme (a clocked audio output simulated in software, optionally played into a
 * file) with DeviceRegistry::instance(), as register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 *
 * @since 3.0.0
 */
ACQSHARED_EXPORT StreamError register_simulated_audio_scheme();

/**
 * Registers the blochsim:// scheme (an MR scanner simulated by the Bloch equations: a reactive FLASH sequence on a
 * brain phantom with k-space, tracker and sequence streams and the feedback output streams pmc and rf) with
 * DeviceRegistry::instance(), as register_brainamp_scheme() does for brainamp://.
 *
 * @return Success, or the error of the registration.
 *
 * @since 3.0.0
 */
ACQSHARED_EXPORT StreamError register_blochsim_scheme();

/**
 * Registers every scheme of this library, as the functions above do one by one; for programs that offer all
 * sources, such as mne_acq.
 *
 * @return Success, or the first error of a registration.
 */
ACQSHARED_EXPORT StreamError register_device_schemes();

} // namespace mne

#endif // ACQ_DEVICE_SCHEMES_H
