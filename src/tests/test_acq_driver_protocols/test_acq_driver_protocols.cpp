//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_driver_protocols.cpp
 * @author   MNE-CPP Authors <info@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Windows acquisition driver protocols with scripted I/O instead of a physical device.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/acq/devices/brainamp/brainamp_driver_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstring>
#include <string>
#include <vector>

using namespace mne;
using namespace mne::detail;

namespace
{

struct FakeAdapter
{
    std::vector<std::string> calls;
    StreamError failure;
    StreamExpected<std::int32_t> state = 0;
    StreamExpected<std::size_t> bytes = std::size_t{0};
    int reads = 0;

    bool queryTypes(std::array<std::uint16_t, 4>& types)
    {
        types = {1, 3, 0, 0};
        return failure.ok();
    }

    StreamError configure(const BrainAmpSetup& setup)
    {
        calls.push_back("configure");
        MNE_CHECK(setup.points == 2 && setup.channels.size() == 2);
        return failure;
    }

    StreamError setActiveHigh()
    {
        calls.push_back("active high");
        return {};
    }

    StreamError start()
    {
        calls.push_back("start");
        return failure;
    }

    void stop()
    {
        calls.push_back("stop");
    }
    void close()
    {
        calls.push_back("close");
    }
    StreamExpected<std::int32_t> errorState()
    {
        return state;
    }

    StreamExpected<std::size_t> readBytes(std::span<std::byte> block)
    {
        ++reads;
        constexpr std::int16_t samples[] = {-32768, 42, 0, 32767, -8, 512};
        if (block.size() != sizeof(samples)) {
            return StreamErrorCode::ShapeMismatch;
        }
        if (bytes && *bytes <= sizeof(samples)) {
            std::memcpy(block.data(), samples, *bytes);
        }
        return bytes;
    }
};

} // namespace

class TestAcqDriverProtocols
{
public:
    void brainAmpLifecycle()
    {
        FakeAdapter io;
        const BrainAmpSetup setup{{0, 32}, 2};
        {
            BrainAmpDriver<FakeAdapter&> driver(io, true, 1080001);
            MNE_COMPARE(driver.description(), std::string("USB adapter, driver 1.08.0001"));
            const auto slots = driver.amplifiers();
            MNE_COMPARE(slots[0], BrainAmpAmplifier::Standard);
            MNE_COMPARE(slots[1], BrainAmpAmplifier::DcMrPlus);
            MNE_COMPARE(slots[2], BrainAmpAmplifier::None);
            MNE_VERIFY(driver.setup(setup).ok());
            MNE_VERIFY(driver.start().ok());
            driver.stop();
            driver.stop();
            MNE_VERIFY(driver.start().ok());
        }
        MNE_COMPARE(io.calls, std::vector<std::string>({"configure", "active high", "start", "stop", "start", "stop", "close"}));
        io.calls.clear();
        io.failure = StreamErrorCode::DeviceIo;
        {
            BrainAmpDriver<FakeAdapter&> driver(io, false, 2000003);
            MNE_COMPARE(driver.description(), std::string("ISA/PCI adapter, driver 2.00.0003"));
            MNE_COMPARE(driver.amplifiers()[0], BrainAmpAmplifier::None);
            MNE_VERIFY(driver.setup(setup) == StreamErrorCode::DeviceIo);
            MNE_VERIFY(driver.start() == StreamErrorCode::DeviceIo);
        }
        MNE_COMPARE(io.calls, std::vector<std::string>({"configure", "start", "close"}));
    }

    void brainAmpBlockPolling()
    {
        FakeAdapter io;
        BrainAmpDriver<FakeAdapter&> driver(io, true, 0);
        MNE_VERIFY(driver.setup(BrainAmpSetup{{0, 32}, 2}).ok());
        MNE_VERIFY(driver.start().ok());
        std::array<std::int16_t, 6> block{};
        io.state = StreamErrorCode::DeviceIo;
        MNE_VERIFY(!driver.read(block));
        io.state = 13;
        const auto fault = driver.read(block);
        MNE_VERIFY(!fault && fault.error() == StreamErrorCode::DeviceIo);
        MNE_VERIFY(fault.error().context().find("13") != std::string_view::npos);
        MNE_COMPARE(io.reads, 0);
        io.state = 0;
        io.bytes = StreamErrorCode::DeviceIo;
        MNE_VERIFY(!driver.read(block));
        // Two points of two signed channels plus a marker word each: 12 bytes, not 6.
        for (std::size_t count : {0U, 6U, 11U, 12U}) {
            io.bytes = count;
            const auto read = driver.read(block);
            MNE_VERIFY(read);
            MNE_COMPARE(*read, count == 12);
        }
        const std::array<std::int16_t, 6> expected = {-32768, 42, 0, 32767, -8, 512};
        MNE_COMPARE(block, expected);
    }
};

MNE_TEST_MAIN(TestAcqDriverProtocols, MNE_TEST(brainAmpLifecycle), MNE_TEST(brainAmpBlockPolling))
