//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Umbrella header of mne_acq, the headless acquisition and stimulation library (standard C++, mne_base and mne_network).
 *
 * Quick start (the complete program; Eigen via the optional eigen_adapters.h):
 * @code
 * #include <mne/acq/eigen_adapters.h>
 * #include <cstdio>
 *
 * using namespace mne;
 * using namespace std::chrono_literals;
 *
 * int main()
 * {
 *     auto source = AcquisitionDevice::open("synthetic://");
 *     if (!source) {
 *         std::fprintf(stderr, "%s\n", source.error().text().c_str());
 *         return 1;
 *     }
 *     auto reader = source->stream().reader(StreamReader::ReadMode::Lossless);
 *     source->start();
 *     Eigen::MatrixXf data;                                // channels x samples, physical units
 *     for (int i = 0; i < 10; ++i) {
 *         auto block = read(*reader, 250, data, 1s);
 *         if (!block) { std::fprintf(stderr, "%s\n", block.error().text().c_str()); return 1; }
 *         std::printf("first sample %llu, lost %llu, ch0 mean %g\n",
 *                     static_cast<unsigned long long>(block->firstSample),
 *                     static_cast<unsigned long long>(block->lost), data.row(0).mean());
 *     }
 *     return 0;                                            // ~AcquisitionDevice stops and closes
 * }
 * @endcode
 *
 * Layers: AcquisitionDevice and DeviceRegistry form the control path; SampleStream, StreamReader, StreamWriter and
 * the views form the data path, which after start() performs no heap allocation and takes no lock, in
 * both directions. Backend authors implement DeviceBackend. The device sources and their simulators are in
 * devices/ (register_device_schemes()), with the SerialPort they use. The Lab Streaming Layer is in lsl/: outlets,
 * inlets and discovery of LSL streams in both directions (LSLStreamOutlet, LSLStreamInlet, resolve_streams()), and
 * the lsl:// source, which a program registers with register_lsl_scheme(). The library builds without Qt and
 * keeps Eigen out of its public headers apart from the optional eigen_adapters.h (D9): the Polhemus
 * coregistration (devices/polhemus) takes and returns std::array positions, quaternions and transforms;
 * FIFF users include fiff/stream_info_conversion.h and link mne_acq_fiff.
 */

#ifndef ACQ_H
#define ACQ_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_global.h"
#include "acquisition_device.h"
#include "clock_model.h"
#include "device_backend.h"
#include "device_control.h"
#include "device_registry.h"
#include "mr_readout.h"
#include "output_capture.h"
#include "ring_memory_location.h"
#include "sample_block.h"
#include "sample_convert.h"
#include "sample_format.h"
#include "sample_stream.h"
#include "stream_error.h"
#include "stream_info.h"
#include "stream_reader.h"
#include "stream_timebase.h"
#include "thread_policy.h"

#include "devices/device_schemes.h"
#include "devices/serial_port.h"

#include "lsl/lsl_backend.h"
#include "lsl/lsl_stream_discovery.h"
#include "lsl/lsl_stream_info.h"
#include "lsl/lsl_stream_inlet.h"
#include "lsl/lsl_stream_outlet.h"

#endif // ACQ_H
