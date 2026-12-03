//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_minimal_program.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The minimal acquisition program: registers its backends explicitly, then records, replays and reads.
 *
 * A program takes only the backends it registers: loading a library registers nothing, so a static link keeps
 * exactly these and drops the others (G15, T13.7). This one registers fiff:// (mne_acq_fiff) and brainamp://
 * (the device library of mne_acq); synthetic:// is built into DeviceRegistry. It checks that the registry lists
 * exactly these three schemes, records two seconds of synthetic:// to a FIFF file with FIFFRecorder, replays the
 * file through fiff:// and reads a simulated BrainAmp through brainamp://, and verifies the sample counts.
 *
 * It needs no data, no Qt and nothing but the standard library. CI builds it statically with dead-code
 * elimination and tracks its size against scripts/quality/static_size_policy.json. Exit code 0 on success,
 * 1 on a failed check.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/acq/fiff/acq_fiff.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

constexpr std::uint64_t kSamples = 2000; // per source: 2 s of synthetic:// at 1 kHz, 0.4 s of brainamp:// at 5 kHz

/** Prints @p message and returns @p ok. */
bool check(bool ok, const std::string& message)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", message.c_str());
    return ok;
}

/** @return The sample count, or the error text, of @p result. */
std::string describe(const StreamExpected<std::uint64_t>& result)
{
    return result ? std::format("{} samples", *result) : result.error().text();
}

/** Reads @p device's stream to its end with a gating reader and returns the samples per channel. */
StreamExpected<std::uint64_t> readAll(AcquisitionDevice& device)
{
    StreamReaderOptions options;
    options.gating = true; // the source waits for this reader, so it reads every sample
    auto reader = device.stream().reader(StreamReader::ReadMode::Lossless, options);
    if (!reader) {
        return reader.error();
    }
    if (const StreamError error = device.start(); !error.ok()) {
        return error;
    }
    std::uint64_t samples = 0;
    while (auto view = reader->acquire(1, std::chrono::seconds(10))) {
        samples += view->sampleCount();
        static_cast<void>(reader->release(*view));
    }
    device.close();
    return samples;
}

/** A directory of its own under the system's temporary directory, removed on destruction. */
class ScratchDirectory
{
public:
    ScratchDirectory()
    : m_path(std::filesystem::temp_directory_path() / std::format("mne_acq_minimal_{:08x}", std::random_device{}()))
    {
        std::filesystem::create_directories(m_path);
    }
    ScratchDirectory(const ScratchDirectory&) = delete;
    ScratchDirectory& operator=(const ScratchDirectory&) = delete;
    ScratchDirectory(ScratchDirectory&&) = delete;
    ScratchDirectory& operator=(ScratchDirectory&&) = delete;
    ~ScratchDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(m_path, ignored);
    }

    /** @return The directory. */
    [[nodiscard]] const std::filesystem::path& path() const noexcept
    {
        return m_path;
    }

private:
    std::filesystem::path m_path;
};

/** Registers the backends of this program and checks that the registry lists exactly them. */
bool registerBackends()
{
    bool ok = check(register_fiff_scheme().ok(), "register_fiff_scheme()");
    ok = check(register_brainamp_scheme().ok(), "register_brainamp_scheme()") && ok;
    ok = check(register_fiff_scheme().ok(), "register_fiff_scheme() again") && ok;

    std::vector<std::string> schemes;
    for (const DeviceSchemeInfo& info : DeviceRegistry::instance().schemes()) {
        schemes.push_back(info.scheme);
    }
    std::ranges::sort(schemes);
    std::string listed;
    for (const std::string& scheme : schemes) {
        listed += (listed.empty() ? "" : ", ") + scheme;
    }
    return check(schemes == std::vector<std::string>{"brainamp", "fiff", "synthetic"},
                 "DeviceRegistry lists exactly the registered schemes: " + listed) &&
        ok;
}

/** Records synthetic:// to @p path and returns the samples per channel on disk. */
StreamExpected<std::uint64_t> record(const std::string& path)
{
    auto device = AcquisitionDevice::open(
        std::format("synthetic://?eeg=8&sfreq=1000&duration={}&realtime=0&seed=7", static_cast<double>(kSamples) / 1000.0));
    if (!device) {
        return device.error();
    }
    FIFFRecorderOptions options;
    options.device = device->description();
    auto recorder = FIFFRecorder::start(device->stream(), path, options);
    if (!recorder) {
        return recorder.error();
    }
    if (const StreamError error = device->start(); !error.ok()) {
        return error;
    }
    while (recorder->isRecording()) { // the session of fixed duration ends the stream and with it the recording
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    device->close();
    if (const StreamError error = recorder->stop(); !error.ok()) {
        return error;
    }
    return recorder->stats().samples;
}

/** Opens @p uri and reads its stream to the end. */
StreamExpected<std::uint64_t> openAndRead(const std::string& uri)
{
    auto device = AcquisitionDevice::open(uri);
    if (!device) {
        return device.error();
    }
    return readAll(*device);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    bool ok = registerBackends();

    const ScratchDirectory scratch;
    const std::string path = (scratch.path() / "synthetic_raw.fif").string();
    const auto recorded = record(path);
    ok = check(recorded && *recorded == kSamples, "synthetic:// recorded to FIFF: " + describe(recorded)) && ok;

    const auto replayed = openAndRead(DeviceURI{"fiff", path, {{"realtime", "0"}}}.toString());
    ok = check(replayed && *replayed == kSamples, "fiff:// replayed " + describe(replayed)) && ok;

    const auto amplified = openAndRead(
        std::format("brainamp://?simulate=1&channels=8&realtime=0&duration={}", static_cast<double>(kSamples) / 5000.0));
    ok = check(amplified && *amplified == kSamples, "brainamp:// (simulated) read " + describe(amplified)) && ok;

    const auto unregistered = AcquisitionDevice::open("lsl://?simulate=1");
    ok = check(!unregistered && unregistered.error().code() == StreamErrorCode::UnknownScheme,
               "lsl://, not registered, is an unknown scheme") &&
        ok;

    std::printf("%s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
