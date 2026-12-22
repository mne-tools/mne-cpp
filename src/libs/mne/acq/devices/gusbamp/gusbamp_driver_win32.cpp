//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     gusbamp_driver_win32.cpp
 * @author   Viktor Klueber <Viktor.Klueber@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     November, 2015
 * @brief    The g.USBamp API (gUSBamp.dll, installed with the amplifier's driver) behind GUSBampTransport.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "gusbamp_driver_p.h"
#include "../../detail/shared_library.h"
#include <windows.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <format>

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

// Structures and entry points of the API, as its documentation declares them
struct GND
{
    BOOL GND1;
    BOOL GND2;
    BOOL GND3;
    BOOL GND4;
};

struct REF
{
    BOOL ref1;
    BOOL ref2;
    BOOL ref3;
    BOOL ref4;
};

struct CHANNEL
{
    UCHAR Channel[16];
};

using POPENDEVICE = HANDLE(__stdcall*)(int iPortNumber);
using POPENDEVICEEX = HANDLE(__stdcall*)(LPSTR lpSerial);
using PCLOSEDEVICE = BOOL(__stdcall*)(HANDLE* hDevice);
using PGETDATA = BOOL(__stdcall*)(HANDLE hDevice, BYTE* pData, DWORD dwSzBuffer, OVERLAPPED* ov);
using PSETBUFFERSIZE = BOOL(__stdcall*)(HANDLE hDevice, WORD wBufferSize);
using PSETSAMPLERATE = BOOL(__stdcall*)(HANDLE hDevice, WORD wSampleRate);
using PSTART = BOOL(__stdcall*)(HANDLE hDevice);
using PSTOP = BOOL(__stdcall*)(HANDLE hDevice);
using PSETCHANNELS = BOOL(__stdcall*)(HANDLE hDevice, UCHAR* ucChannels, UCHAR ucSizeChannels);
using PRESETTRANSFER = BOOL(__stdcall*)(HANDLE hDevice);
using PGETSERIAL = BOOL(__stdcall*)(HANDLE hDevice, LPSTR lpstrSerial, UINT uiSize);
using PENABLETRIGGERLINE = BOOL(__stdcall*)(HANDLE hDevice, BOOL bEnable);
using PGETIMPEDANCE = BOOL(__stdcall*)(HANDLE hDevice, UCHAR Channel, double* Impedance);
using PSETBANDPASS = BOOL(__stdcall*)(HANDLE hDevice, UCHAR ucChannel, int index);
using PSETNOTCH = BOOL(__stdcall*)(HANDLE hDevice, UCHAR ucChannel, int index);
using PSETMODE = BOOL(__stdcall*)(HANDLE hDevice, UCHAR ucMode);
using PSETGROUND = BOOL(__stdcall*)(HANDLE hDevice, GND CommonGround);
using PSETREFERENCE = BOOL(__stdcall*)(HANDLE hDevice, REF CommonReference);
using PSETBIPOLAR = BOOL(__stdcall*)(HANDLE hDevice, CHANNEL bipoChannel);
using PENABLESC = BOOL(__stdcall*)(HANDLE hDevice, BOOL bEnable);
using PSETSLAVE = BOOL(__stdcall*)(HANDLE hDevice, BOOL bSlave);
using PGETLASTERROR = BOOL(__stdcall*)(WORD* wErrorCode, char* pLastError);

constexpr UCHAR kModeNormal = 0;
constexpr int kPorts = 16;          // USB ports the API enumerates
constexpr DWORD kStopWaitMs = 1000; // for pending transfers when stopping

/** The API's entry points. */
struct Api
{
    SharedLibrary library;
    POPENDEVICE openDevice = nullptr;
    POPENDEVICEEX openDeviceEx = nullptr;
    PCLOSEDEVICE closeDevice = nullptr;
    PGETDATA getData = nullptr;
    PSETBUFFERSIZE setBufferSize = nullptr;
    PSETSAMPLERATE setSampleRate = nullptr;
    PSTART start = nullptr;
    PSTOP stop = nullptr;
    PSETCHANNELS setChannels = nullptr;
    PRESETTRANSFER resetTransfer = nullptr;
    PGETSERIAL getSerial = nullptr;
    PENABLETRIGGERLINE enableTriggerLine = nullptr;
    PGETIMPEDANCE getImpedance = nullptr;
    PSETBANDPASS setBandPass = nullptr;
    PSETNOTCH setNotch = nullptr;
    PSETMODE setMode = nullptr;
    PSETGROUND setGround = nullptr;
    PSETREFERENCE setReference = nullptr;
    PSETBIPOLAR setBipolar = nullptr;
    PENABLESC enableSc = nullptr;
    PSETSLAVE setSlave = nullptr;
    PGETLASTERROR getLastError = nullptr;

    /** @return The API's last error message after @p what. */
    [[nodiscard]] StreamError error(const std::string& what) const
    {
        WORD code = 0;
        std::array<char, 1024> text{};
        if (getLastError != nullptr && getLastError(&code, text.data())) {
            return {StreamErrorCode::DeviceIo, std::format("{}: {} (g.USBamp error {})", what, text.data(), code)};
        }
        return {StreamErrorCode::DeviceIo, what};
    }
};

template<typename Function>
StreamError resolve(const SharedLibrary& library, Function& function, const char* name)
{
    function = reinterpret_cast<Function>(library.symbol(name));
    if (function == nullptr) {
        return {StreamErrorCode::BackendUnavailable, std::format("the g.USBamp API lacks {}; update the amplifier's driver", name)};
    }
    return {};
}

StreamExpected<std::shared_ptr<const Api>> loadApi()
{
    // Only from the system directory, where the driver installs it, so no other copy can be planted
    char system[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryA(system, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return StreamError(StreamErrorCode::BackendUnavailable, "the Windows system directory is unknown");
    }
    auto library = SharedLibrary::load({std::string(system) + "\\gUSBamp.dll"});
    if (!library) {
        return StreamError(StreamErrorCode::BackendUnavailable,
                           "the g.USBamp API is not installed; install the amplifier's driver (" + library.error().text() + ")");
    }
    auto api = std::make_shared<Api>();
    api->library = std::move(*library);
    const SharedLibrary& l = api->library;
    for (const StreamError& e :
         {resolve(l, api->openDevice, "GT_OpenDevice"), resolve(l, api->openDeviceEx, "GT_OpenDeviceEx"),
          resolve(l, api->closeDevice, "GT_CloseDevice"), resolve(l, api->getData, "GT_GetData"),
          resolve(l, api->setBufferSize, "GT_SetBufferSize"), resolve(l, api->setSampleRate, "GT_SetSampleRate"),
          resolve(l, api->start, "GT_Start"), resolve(l, api->stop, "GT_Stop"), resolve(l, api->setChannels, "GT_SetChannels"),
          resolve(l, api->resetTransfer, "GT_ResetTransfer"), resolve(l, api->getSerial, "GT_GetSerial"),
          resolve(l, api->enableTriggerLine, "GT_EnableTriggerLine"), resolve(l, api->getImpedance, "GT_GetImpedance"),
          resolve(l, api->setBandPass, "GT_SetBandPass"), resolve(l, api->setNotch, "GT_SetNotch"), resolve(l, api->setMode, "GT_SetMode"),
          resolve(l, api->setGround, "GT_SetGround"), resolve(l, api->setReference, "GT_SetReference"),
          resolve(l, api->setBipolar, "GT_SetBipolar"), resolve(l, api->enableSc, "GT_EnableSC"), resolve(l, api->setSlave, "GT_SetSlave"),
          resolve(l, api->getLastError, "GT_GetLastError")}) {
        if (!e.ok()) {
            return e;
        }
    }
    return std::shared_ptr<const Api>(std::move(api));
}

/** One open unit. Handles and native event storage stay here, not in the portable queue. */
struct Unit
{
    std::shared_ptr<const Api> api;
    std::string serial;
    HANDLE handle = nullptr;
    std::array<OVERLAPPED, kGusbampQueue> overlapped{};

    void close()
    {
        api->closeDevice(&handle);
    }

    StreamError prepare(std::size_t slot)
    {
        overlapped[slot] = {};
        overlapped[slot].hEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        if (overlapped[slot].hEvent == nullptr) {
            return {StreamErrorCode::OutOfMemory, "no event for a g.USBamp transfer"};
        }
        return {};
    }

    StreamError start()
    {
        if (!api->start(handle)) {
            return api->error("g.USBamp " + serial + " did not start");
        }
        return {};
    }

    void drain(std::size_t slot)
    {
        WaitForSingleObject(overlapped[slot].hEvent, kStopWaitMs);
    }

    void stop()
    {
        api->stop(handle);
        api->resetTransfer(handle);
    }

    void release(std::size_t slot)
    {
        CloseHandle(overlapped[slot].hEvent);
        overlapped[slot].hEvent = nullptr;
    }

    StreamExpected<std::size_t> wait(std::size_t slot, std::chrono::milliseconds timeout)
    {
        const DWORD waited = WaitForSingleObject(overlapped[slot].hEvent, static_cast<DWORD>(timeout.count()));
        if (waited == WAIT_TIMEOUT) {
            return StreamErrorCode::Timeout;
        }
        DWORD bytes = 0;
        if (waited != WAIT_OBJECT_0 || !GetOverlappedResult(handle, &overlapped[slot], &bytes, FALSE)) {
            return StreamError(StreamErrorCode::DeviceIo, std::format("the transfer of g.USBamp {} failed (error {})", serial, GetLastError()));
        }
        return static_cast<std::size_t>(bytes);
    }

    StreamExpected<double> impedance(std::uint8_t input)
    {
        double value = 0.0;
        if (!api->getImpedance(handle, input, &value)) {
            return api->error(std::format("g.USBamp {} did not measure input {}", serial, input));
        }
        return value;
    }

    /** Raw signals: no filters, unipolar, no common ground or reference; the master is the first unit. */
    StreamError configure(const GUSBampSetup& setup, bool master)
    {
        std::vector<UCHAR> inputs(setup.inputs.begin(), setup.inputs.end());
        const std::string name = "g.USBamp " + serial;
        if (!api->setMode(handle, kModeNormal) || !api->setSlave(handle, master ? FALSE : TRUE) ||
            !api->setSampleRate(handle, setup.rate) || !api->setBufferSize(handle, setup.scans) ||
            !api->setChannels(handle, inputs.data(), static_cast<UCHAR>(inputs.size())) ||
            !api->enableTriggerLine(handle, setup.trigger && master ? TRUE : FALSE) || !api->enableSc(handle, FALSE) ||
            !api->setBipolar(handle, CHANNEL{}) || !api->setReference(handle, REF{}) || !api->setGround(handle, GND{})) {
            return api->error(name + " refused the setup");
        }
        for (const UCHAR input : inputs) {
            if (!api->setBandPass(handle, input, -1) || !api->setNotch(handle, input, -1)) {
                return api->error(name + " refused to turn off its filters");
            }
        }
        return {};
    }

    StreamError queue(std::size_t slot, std::span<std::byte> buffer)
    {
        if (!api->getData(handle, reinterpret_cast<BYTE*>(buffer.data()), static_cast<DWORD>(buffer.size()), &overlapped[slot])) {
            return api->error("g.USBamp " + serial + " refused a transfer");
        }
        return {};
    }
};

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

StreamExpected<std::vector<std::string>> mne::detail::list_gusbamp_units()
{
    auto api = loadApi();
    if (!api) {
        return api.error();
    }
    std::vector<std::string> serials;
    for (int port = 0; port < kPorts; ++port) {
        HANDLE handle = (*api)->openDevice(port);
        if (handle == nullptr) {
            continue;
        }
        std::array<char, 16> serial{};
        if ((*api)->getSerial(handle, serial.data(), static_cast<UINT>(serial.size()))) {
            serials.emplace_back(serial.data());
        }
        (*api)->closeDevice(&handle);
    }
    return serials;
}

//=============================================================================================================

StreamExpected<std::unique_ptr<GUSBampTransport>> mne::detail::open_gusbamp_driver(std::span<const std::string> serials)
{
    auto api = loadApi();
    if (!api) {
        return api.error();
    }
    std::vector<std::string> wanted(serials.begin(), serials.end());
    if (wanted.empty()) {
        auto units = list_gusbamp_units();
        if (!units) {
            return units.error();
        }
        if (units->empty()) {
            return StreamError(StreamErrorCode::DeviceNotFound, "no g.USBamp is connected");
        }
        wanted.push_back(units->front());
    }
    auto driver = std::make_unique<GUSBampDriver<Unit>>();
    for (const std::string& serial : wanted) {
        std::string name = serial; // the API takes a mutable string
        HANDLE handle = (*api)->openDeviceEx(name.data());
        if (handle == nullptr) {
            return StreamError(StreamErrorCode::DeviceNotFound, std::format("no g.USBamp {} is connected", serial));
        }
        driver->addUnit(Unit{*api, serial, handle, {}});
    }
    return std::unique_ptr<GUSBampTransport>(std::move(driver));
}
