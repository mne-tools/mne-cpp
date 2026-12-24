//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Verify clock alignment using only the installed acquisition component.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>

#ifdef EIGEN_WORLD_VERSION
#error The installed acquisition API included Eigen
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdlib>

int main()
{
    mne::StreamTimebase reference;
    reference.domain = mne::clock_domain_id("sdk");
    reference.ticksPerSecond = 1000;
    reference.lock = mne::ClockLockState::PhaseLocked;
    auto target = reference;
    target.ticksPerSample = 4;
    target.lock = mne::ClockLockState::Declared;

    // The 250 Hz stream starts 3 ms after the 1 kHz reference. Its sample 50 falls at 203 ms.
    const mne::SyncMarker markers[]{{10, 43, 0}, {110, 443, 0}};
    const auto aligned = mne::verify(target, markers, reference, 0, 100);
    if (!aligned) {
        return EXIT_FAILURE;
    }
    const auto sample = mne::map_sample_exact(reference, *aligned, 203);
    return sample && *sample == 50 ? EXIT_SUCCESS : EXIT_FAILURE;
}
