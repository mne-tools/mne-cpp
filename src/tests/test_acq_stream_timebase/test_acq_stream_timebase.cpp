//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_stream_timebase.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests for sample-exact clock domains: map_sample_exact(), verify() and the host-time clock model.
 *
 * Numbers mirror a Spectrum setup: a 10 GHz domain tick, an 80 MS/s receive card (125 ticks per sample)
 * and a 1.25 GS/s transmit card (8 ticks per sample) that schedules in steps of 32 samples.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/acq/clock_model.h>
#include <mne/acq/stream_timebase.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <limits>
#include <vector>
#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{
constexpr std::uint64_t kTicksPerSecond = 10'000'000'000ULL;

StreamTimebase receive(std::uint64_t domain)
{
    StreamTimebase tb;
    tb.domain = domain;
    tb.ticksPerSecond = kTicksPerSecond;
    tb.ticksPerSample = 125;
    tb.originTick = 0;
    tb.lock = ClockLockState::PhaseLocked;
    return tb;
}

StreamTimebase transmit(std::uint64_t domain, ClockLockState lock, std::int64_t origin = 0)
{
    StreamTimebase tb;
    tb.domain = domain;
    tb.ticksPerSecond = kTicksPerSecond;
    tb.ticksPerSample = 8;
    tb.sampleAlignment = 32;
    tb.originTick = origin;
    tb.lock = lock;
    return tb;
}

// Loop-back markers: the transmit card emits an edge every `every` samples; its true tick period is
// 8 * (1 + driftPpm * 1e-6) and its true origin trueOrigin. The receive card records the edge.
std::vector<SyncMarker> markers(std::int64_t trueOrigin, double driftPpm, std::uint64_t count, std::uint64_t every)
{
    std::vector<SyncMarker> out;
    for (std::uint64_t i = 0; i < count; ++i) {
        const std::uint64_t txSample = 1000 + i * every;
        const double tick = static_cast<double>(trueOrigin) + static_cast<double>(txSample) * 8.0 * (1.0 + driftPpm * 1e-6);
        const auto whole = static_cast<std::int64_t>(std::floor(tick));
        SyncMarker m;
        m.targetSample = txSample;
        m.referenceSample = static_cast<std::uint64_t>(whole / 125);
        m.subTicks = whole % 125;
        out.push_back(m);
    }
    return out;
}
} // namespace

//=============================================================================================================

class TestStreamTimebase
{
public:
    void testDomainId();
    void testMapRequiresPhaseLock();
    void testMapOnGridAndRounding();
    void testMapBeforeStart();
    void testMapRange();
    void testVerifyPromotesDeclared();
    void testVerifyDetectsDrift();
    void testVerifyRejectsInsufficientMarkers();
    void testVerifyFrequencyLockedSingleMarker();
    void testClockModelRoundTrip();
    void testClockModelLargeCounters();
};

//=============================================================================================================

void TestStreamTimebase::testDomainId()
{
    MNE_COMPARE(clock_domain_id("spectrum:12345"), clock_domain_id("spectrum:12345"));
    MNE_VERIFY(clock_domain_id("spectrum:12345") != clock_domain_id("spectrum:12346"));
    MNE_VERIFY(clock_domain_id("") != 0);
}

//=============================================================================================================

void TestStreamTimebase::testMapRequiresPhaseLock()
{
    const auto dom = clock_domain_id("spectrum:1");
    MNE_VERIFY(map_sample_exact(receive(dom), transmit(dom, ClockLockState::Declared), 8).error() ==
               StreamErrorCode::NotSynchronized);
    MNE_VERIFY(map_sample_exact(receive(dom), transmit(dom, ClockLockState::FrequencyLocked), 8).error() ==
               StreamErrorCode::NotSynchronized);
    MNE_VERIFY(map_sample_exact(receive(dom), transmit(clock_domain_id("other"), ClockLockState::PhaseLocked), 8).error() ==
               StreamErrorCode::NotSynchronized);
    MNE_VERIFY(map_sample_exact(receive(0), transmit(0, ClockLockState::PhaseLocked), 8).error() ==
               StreamErrorCode::NotSynchronized);
}

//=============================================================================================================

void TestStreamTimebase::testMapOnGridAndRounding()
{
    const auto dom = clock_domain_id("spectrum:1");
    const StreamTimebase rx = receive(dom);
    const StreamTimebase tx = transmit(dom, ClockLockState::PhaseLocked, 1000);

    auto onGrid = map_sample_exact(rx, tx, 8); // tick 1000 = tx sample 0
    MNE_VERIFY(onGrid);
    MNE_COMPARE(*onGrid, std::uint64_t(0));
    auto nextStep = map_sample_exact(rx, tx, 8, 256); // 32 tx samples later
    MNE_VERIFY(nextStep);
    MNE_COMPARE(*nextStep, std::uint64_t(32));
    MNE_VERIFY(map_sample_exact(rx, tx, 8, 8).error() == StreamErrorCode::NotOnGrid);
    MNE_COMPARE(*map_sample_exact(rx, tx, 8, 8, SampleRounding::Floor), std::uint64_t(0));
    MNE_COMPARE(*map_sample_exact(rx, tx, 8, 8, SampleRounding::Ceil), std::uint64_t(32));

    // Exactness over a long run: one second of receive samples maps without accumulated error.
    auto far = map_sample_exact(rx, tx, 8 + 80'000'000ULL);
    MNE_VERIFY(far);
    MNE_COMPARE(*far, std::uint64_t(1'250'000'000ULL));
}

//=============================================================================================================

void TestStreamTimebase::testMapRange()
{
    // Every window of one stream against every sample of the other: a sample belongs to the mapped range
    // exactly when its instant lies in the window's half-open time span. Rates 3:7 share no factor; origins
    // differ in both directions.
    const auto dom = clock_domain_id("multi");
    for (const std::int64_t origin : {std::int64_t(-10), std::int64_t(0), std::int64_t(5)}) {
        StreamTimebase a = receive(dom);
        a.ticksPerSample = 3;
        StreamTimebase b = receive(dom);
        b.ticksPerSample = 7;
        b.sampleAlignment = 4; // the scheduling grid does not restrict which samples are read
        b.originTick = origin;
        for (std::uint64_t first = 0; first < 40; ++first) {
            for (std::uint64_t end = first; end < first + 12; ++end) {
                auto range = map_range_exact(a, b, first, end);
                MNE_VERIFY(range);
                std::uint64_t lo = 0;
                std::uint64_t hi = 0;
                bool any = false;
                for (std::uint64_t k = 0; k < 40; ++k) {
                    const std::int64_t t = b.tickOf(k);
                    if (t >= a.tickOf(first) && t < a.tickOf(end)) {
                        lo = any ? lo : k;
                        hi = k + 1;
                        any = true;
                    }
                }
                MNE_COMPARE(range->end - range->first, hi - lo);
                if (any) {
                    MNE_COMPARE(range->first, lo);
                }
            }
        }
    }

    // Exact over long runs, and the result does not depend on how a recording is cut into windows.
    StreamTimebase eeg = receive(dom);
    eeg.ticksPerSample = 2; // 1 kHz on a 2 kHz tick
    StreamTimebase fnirs = receive(dom);
    fnirs.ticksPerSample = 200; // 10 Hz
    auto day = map_range_exact(eeg, fnirs, 0, 86'400'000ULL);
    MNE_VERIFY(day);
    MNE_COMPARE(day->end, std::uint64_t(864'000));
    auto left = map_range_exact(eeg, fnirs, 0, 12'345);
    auto right = map_range_exact(eeg, fnirs, 12'345, 86'400'000ULL);
    MNE_VERIFY(left && right && left->end == right->first && right->end == day->end);

    MNE_VERIFY(map_range_exact(eeg, fnirs, 5, 4).error() == StreamErrorCode::InvalidParameter);
    MNE_VERIFY(map_range_exact(eeg, transmit(dom, ClockLockState::Declared), 0, 1).error() == StreamErrorCode::NotSynchronized);
}

//=============================================================================================================

void TestStreamTimebase::testMapBeforeStart()
{
    const auto dom = clock_domain_id("spectrum:1");
    MNE_VERIFY(map_sample_exact(receive(dom), transmit(dom, ClockLockState::PhaseLocked, 1000), 0).error() ==
               StreamErrorCode::BeforeStart);
}

//=============================================================================================================

void TestStreamTimebase::testVerifyPromotesDeclared()
{
    const auto dom = clock_domain_id("scanner");
    const std::int64_t trueOrigin = 123'457;
    const auto obs = markers(trueOrigin, 0.0, 5, 1'000'000);
    auto tx = verify(transmit(dom, ClockLockState::Declared), obs, receive(dom), 2);
    MNE_VERIFY(tx);
    MNE_COMPARE(tx->lock, ClockLockState::PhaseLocked);
    MNE_COMPARE(tx->originTick, trueOrigin);
    MNE_COMPARE(tx->originUncertaintyTicks, std::uint64_t(0));

    // After verification the instant of transmit sample 4096 maps back to exactly that sample.
    const StreamTimebase rx = receive(dom);
    const std::uint64_t rxSample = static_cast<std::uint64_t>(tx->tickOf(4'096) / 125);
    auto back = map_sample_exact(rx, *tx, rxSample, tx->tickOf(4'096) - rx.tickOf(rxSample));
    MNE_VERIFY(back);
    MNE_COMPARE(*back, std::uint64_t(4'096));
}

//=============================================================================================================

void TestStreamTimebase::testVerifyDetectsDrift()
{
    const auto dom = clock_domain_id("scanner");
    const auto obs = markers(5'000, 1.0, 5, 1'000'000); // 1 ppm: 8 ticks over 10^6 samples
    MNE_VERIFY(verify(transmit(dom, ClockLockState::Declared), obs, receive(dom), 2).error() ==
               StreamErrorCode::NotSynchronized);
}

//=============================================================================================================

void TestStreamTimebase::testVerifyRejectsInsufficientMarkers()
{
    const auto dom = clock_domain_id("scanner");
    const auto one = markers(5'000, 0.0, 1, 1);
    MNE_VERIFY(verify(transmit(dom, ClockLockState::Declared), one, receive(dom), 2).error() ==
               StreamErrorCode::NotSynchronized);
    const auto close = markers(5'000, 0.0, 3, 10);
    MNE_VERIFY(verify(transmit(dom, ClockLockState::Declared), close, receive(dom), 2).error() ==
               StreamErrorCode::NotSynchronized);
    MNE_VERIFY(verify(transmit(clock_domain_id("x"), ClockLockState::Declared), markers(5'000, 0.0, 5, 1'000'000),
                      receive(dom), 2)
                   .error() == StreamErrorCode::NotSynchronized);
    StreamTimebase unlockedReference = receive(dom);
    unlockedReference.lock = ClockLockState::FrequencyLocked;
    MNE_VERIFY(verify(transmit(dom, ClockLockState::Declared), markers(5'000, 0.0, 5, 1'000'000), unlockedReference, 2)
                   .error() == StreamErrorCode::NotSynchronized);
    MNE_VERIFY(verify(transmit(dom, ClockLockState::Free), markers(5'000, 0.0, 5, 1'000'000), receive(dom), 2).error() ==
               StreamErrorCode::NotSynchronized);
}

//=============================================================================================================

void TestStreamTimebase::testVerifyFrequencyLockedSingleMarker()
{
    const auto dom = clock_domain_id("spectrum:1");
    auto tx = verify(transmit(dom, ClockLockState::FrequencyLocked), markers(777, 0.0, 1, 1), receive(dom), 0);
    MNE_VERIFY(tx);
    MNE_COMPARE(tx->lock, ClockLockState::PhaseLocked);
    MNE_COMPARE(tx->originTick, std::int64_t(777));
}

//=============================================================================================================

void TestStreamTimebase::testClockModelRoundTrip()
{
    ClockModel in;
    in.sfreq = 1000.0;
    in.anchorSample = 500;
    in.anchorHostNs = 2'000'000'000;
    in.pipelineDelayNs = 3'000'000;
    ClockModel out = in;
    out.output = true;
    out.sfreq = 20'000.0;
    out.anchorSample = 0;
    out.anchorHostNs = 1'000'000'000;
    out.pipelineDelayNs = 1'000'000;

    MNE_COMPARE(in.physicalNs(500), std::int64_t(1'997'000'000));
    MNE_COMPARE(in.sampleAt(in.physicalNs(1234)), std::uint64_t(1234));
    MNE_COMPARE(out.sampleAt(out.physicalNs(98'765)), std::uint64_t(98'765));
    // Input sample 500 happened at 1.997 s; the output emits at 1.997 s the sample handed over at 1.996 s.
    MNE_COMPARE(map_sample(in, out, 500), std::uint64_t(19'920));
}

//=============================================================================================================

void TestStreamTimebase::testClockModelLargeCounters()
{
    constexpr auto maxSample = std::numeric_limits<std::uint64_t>::max();
    constexpr auto maxTime = std::numeric_limits<std::int64_t>::max();
    constexpr auto minTime = std::numeric_limits<std::int64_t>::min();
    ClockModel clock;
    clock.anchorSample = maxSample - 4;
    clock.sfreq = 1000;
    clock.anchorHostNs = maxTime - 5'000'000;
    clock.pipelineDelayNs = 250'000;
    // At 1 kHz each adjacent sample differs by exactly 1 ms. Neither anchor fits in double.
    for (bool output : {false, true}) {
        clock.output = output;
        const auto t = maxTime - (output ? 4'750'000 : 5'250'000);
        MNE_COMPARE(clock.physicalNs(maxSample - 5), t - 1'000'000);
        MNE_COMPARE(clock.physicalNs(maxSample - 3), t + 1'000'000);
        MNE_COMPARE(clock.sampleAt(t - 500'001), maxSample - 5);
        MNE_COMPARE(clock.sampleAt(t - 500'000), maxSample - 4);
        MNE_COMPARE(clock.sampleAt(t + 499'999), maxSample - 4);
        MNE_COMPARE(clock.sampleAt(t + 500'000), maxSample - 3);
        MNE_COMPARE(clock.sampleAt(maxTime), maxSample);
    }
    MNE_COMPARE(clock.physicalNs(0), minTime);
    clock.anchorSample = 0;
    MNE_COMPARE(clock.physicalNs(5), maxTime);
    MNE_COMPARE(clock.sampleAt(minTime), std::uint64_t{0});
    // 2^63 ns / 2^30 ns per sample = 2^33 samples, crossing the signed timestamp boundary.
    clock.anchorHostNs = minTime;
    clock.pipelineDelayNs = 0;
    clock.sfreq = 1e9 / 0x1p30;
    MNE_COMPARE(clock.sampleAt(0), 1ULL << 33);
    MNE_COMPARE(clock.physicalNs(1ULL << 33), std::int64_t{0});
}

//=============================================================================================================

MNE_TEST_MAIN(TestStreamTimebase, MNE_TEST(testDomainId), MNE_TEST(testMapRequiresPhaseLock), MNE_TEST(testMapOnGridAndRounding), MNE_TEST(testMapBeforeStart), MNE_TEST(testMapRange), MNE_TEST(testVerifyPromotesDeclared), MNE_TEST(testVerifyDetectsDrift), MNE_TEST(testVerifyRejectsInsufficientMarkers), MNE_TEST(testVerifyFrequencyLockedSingleMarker), MNE_TEST(testClockModelRoundTrip), MNE_TEST(testClockModelLargeCounters))
