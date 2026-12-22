//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     brainamp_driver_win32.cpp
 * @author   Viktor Klueber <Viktor.Klueber@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     October, 2016
 * @brief    The BrainAmp Windows driver (USB adapter or ISA/PCI host adapter) behind BrainAmpTransport.
 *
 * Talks to the kernel driver through DeviceIoControl with the codes and BA_SETUP layout of Brain Products'
 * BrainAmpIoCtl.h, which is not redistributable and is found through MNE_BRAINAMP_SDK_DIR.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brainamp_driver_p.h"
#include <windows.h>
#include <BrainAmpIoCtl.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstring>
#include <format>
#include <type_traits>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::detail;

//=============================================================================================================
// STATIC HELPERS
//=============================================================================================================

namespace
{

StreamError ioError(const char* what)
{
    return {StreamErrorCode::DeviceIo, std::format("BrainAmp {} failed, Windows error {}", what, ::GetLastError())};
}

struct WindowsAdapter
{
    HANDLE m_device;

    void close()
    {
        ::CloseHandle(m_device);
    }

    bool queryTypes(std::array<std::uint16_t, 4>& types)
    {
        DWORD returned = 0;
        return ::DeviceIoControl(m_device, IOCTL_BA_AMPLIFIER_TYPE, nullptr, 0, types.data(), sizeof(types), &returned, nullptr) != FALSE;
    }

    StreamError configure(const BrainAmpSetup& setup)
    {
        BA_SETUP ba;
        std::memset(&ba, 0, sizeof(ba));
        ba.nChannels = static_cast<decltype(ba.nChannels)>(setup.channels.size());
        for (std::size_t i = 0; i < setup.channels.size(); ++i) {
            ba.nChannelList[i] = static_cast<std::remove_cvref_t<decltype(ba.nChannelList[0])>>(setup.channels[i]);
            ba.nResolution[i] = static_cast<std::remove_cvref_t<decltype(ba.nResolution[0])>>(setup.resolution);
            ba.n250Hertz[i] = setup.lowPass250Hz ? 1 : 0;
            ba.nDCCoupling[i] = setup.dcCoupling ? 1 : 0;
        }
        ba.nPoints = static_cast<decltype(ba.nPoints)>(setup.points);
        ba.nHoldValue = 0; // marker word without trigger
        DWORD returned = 0;
        if (!::DeviceIoControl(m_device, IOCTL_BA_SETUP, &ba, sizeof(ba), nullptr, 0, &returned, nullptr)) {
            return ioError("setup");
        }
        return {};
    }

    StreamError setActiveHigh()
    {
        DWORD returned = 0;
        USHORT pullUp = 0; // trigger inputs are active high
        if (!::DeviceIoControl(m_device, IOCTL_BA_DIGITALINPUT_PULL_UP, &pullUp, sizeof(pullUp), nullptr, 0, &returned, nullptr)) {
            return ioError("trigger input set-up");
        }
        return {};
    }

    StreamError start()
    {
        LONG type = 1; // impedance measurement is 0, data acquisition 1
        DWORD returned = 0;
        if (!::DeviceIoControl(m_device, IOCTL_BA_START, &type, sizeof(type), nullptr, 0, &returned, nullptr)) {
            return ioError("start");
        }
        return {};
    }

    void stop()
    {
        DWORD returned = 0;
        ::DeviceIoControl(m_device, IOCTL_BA_STOP, nullptr, 0, nullptr, 0, &returned, nullptr);
    }

    StreamExpected<std::int32_t> errorState()
    {
        LONG state = 0;
        DWORD returned = 0;
        if (!::DeviceIoControl(m_device, IOCTL_BA_ERROR_STATE, nullptr, 0, &state, sizeof(state), &returned, nullptr)) {
            return ioError("error state query");
        }
        return static_cast<std::int32_t>(state);
    }

    StreamExpected<std::size_t> readBytes(std::span<std::byte> block)
    {
        DWORD returned = 0;
        if (!::ReadFile(m_device, block.data(), static_cast<DWORD>(block.size()), &returned, nullptr)) {
            return ioError("read");
        }
        return static_cast<std::size_t>(returned);
    }
};

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

StreamExpected<std::unique_ptr<BrainAmpTransport>> mne::detail::openBrainAmpDriver()
{
    constexpr DWORD kFlags = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH;
    bool usb = true;
    HANDLE device = ::CreateFileA(DEVICE_USB, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, kFlags, nullptr);
    if (device == INVALID_HANDLE_VALUE) {
        usb = false;
        device = ::CreateFileA(DEVICE_PCI, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, kFlags, nullptr);
    }
    if (device == INVALID_HANDLE_VALUE) {
        return StreamError(StreamErrorCode::DeviceNotFound, "no BrainAmp USB adapter and no ISA/PCI adapter found");
    }
    DWORD version = 0;
    DWORD returned = 0;
    ::DeviceIoControl(device, IOCTL_BA_DRIVERVERSION, nullptr, 0, &version, sizeof(version), &returned, nullptr);
    return std::unique_ptr<BrainAmpTransport>(std::make_unique<BrainAmpDriver<WindowsAdapter>>(WindowsAdapter{device}, usb, version));
}
