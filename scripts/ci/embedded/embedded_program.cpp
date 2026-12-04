//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     embedded_program.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Uses mne_base, mne_network and mne_acq built without exceptions and RTTI (D21): a parallel reduction
 *           on fixed partitions, errors as values, a socket and a synthetic acquisition stream.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/base/base.h>
#include <mne/network/network.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <numeric>
#include <vector>

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    mne::ThreadPool pool(3);
    std::vector<double> data(100000);
    std::iota(data.begin(), data.end(), 0.0);
    std::vector<double> partial(16, 0.0);
    pool.parallel_for_partitions(0, data.size(), partial.size(), [&](std::size_t p, std::size_t first, std::size_t last) {
        partial[p] = std::accumulate(data.begin() + static_cast<std::ptrdiff_t>(first), data.begin() + static_cast<std::ptrdiff_t>(last), 0.0);
    });
    const double sum = std::accumulate(partial.begin(), partial.end(), 0.0);

    const mne::Expected<int> parsed = mne::Expected<int>(42);
    mne::TCPSocket socket;

    // One second of an 8-channel synthetic source at 1 kHz, read as fast as it is produced
    std::uint64_t samples = 0;
    auto device = mne::AcquisitionDevice::open("synthetic://?eeg=8&sfreq=1000&duration=1&realtime=0&seed=7");
    if (device) {
        mne::StreamReaderOptions options;
        options.gating = true;
        auto reader = device->stream().reader(mne::StreamReader::ReadMode::Lossless, options);
        if (reader && device->start().ok()) {
            while (auto view = reader->acquire(1, std::chrono::seconds(10))) {
                samples += view->sampleCount();
                static_cast<void>(reader->release(*view));
            }
        }
        device->close();
    }

    const bool ok = sum == 0.5 * 99999.0 * 100000.0 && parsed.value() == 42 && !socket.is_open() && samples == 1000;
    std::printf("embedded build: %s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
