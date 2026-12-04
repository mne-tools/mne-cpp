//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     device_backend_impl.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Private state of DeviceBackend, shared with AcquisitionDevice.
 */

#ifndef ACQ_DEVICE_BACKEND_IMPL_H
#define ACQ_DEVICE_BACKEND_IMPL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../device_backend.h"
#include "control_queue.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <memory>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

struct DeviceBackend::Impl
{
    std::vector<SampleStream> streams;
    std::vector<std::unique_ptr<StreamWriter>> writers;
    std::vector<std::unique_ptr<StreamReader>> deviceReaders;
    std::vector<std::unique_ptr<OutputCapture>> captures;
    detail::ControlQueue<DeviceControlEvent, 256> controlEvents; // backend threads push, the device's users pop
    bool sealed = false;                                         // set when an AcquisitionDevice takes the backend; no streams are added afterwards

    // First reported error wins: 0 = none, 1 = being written, 2 = readable.
    std::atomic<int> errorState{0};
    StreamError error;

    [[nodiscard]] bool failed() const noexcept
    {
        return errorState.load(std::memory_order_acquire) == 2;
    }
};

namespace detail
{

/** Gives AcquisitionDevice access to the private state of the backend it owns. */
struct BackendAccess
{
    static DeviceBackend::Impl& state(const DeviceBackend& backend) noexcept
    {
        return *backend.m_pImpl;
    }
};

} // namespace detail

} // namespace mne

#endif // ACQ_DEVICE_BACKEND_IMPL_H
