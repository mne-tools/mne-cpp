//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan_frames.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Deterministic replay of Scan's sensory schedule. No participant display or hardware.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "scan_frame_schedule.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{
using Schedule = ScanFrameSchedule;
using Source = Schedule::Source;
using Status = Schedule::Status;
using Cue = Schedule::Cue;
using Gauge = Schedule::Gauge;
using Request = Schedule::Request;

constexpr Schedule::Time first{9007199254740993ns};
constexpr std::uint64_t event = 5000000001ULL;
constexpr std::int64_t sample = 6000000002LL;
constexpr Request cue{event, sample, Cue{7}};

bool blank(const Schedule::Frame& frame)
{
    return std::holds_alternative<std::monostate>(frame.visual);
}
} // namespace

//=============================================================================================================

class TestScanFrames
{
public:
    void replay()
    {
        // 100 Hz: slot k spans [10k, 10(k+1)) ms, independent of previous submission jitter.
        constexpr std::array<std::chrono::nanoseconds, 5> offsets{0ms, 13ms, 20ms, 40ms - 1ns, 50ms};
        constexpr std::array expected{Status::OnTime, Status::Late, Status::OnTime, Status::Late, Status::Missed};
        constexpr std::array requests{cue, Request{event + 1, sample + 4, Gauge{0.25, first + 5ms}}, Request{event + 2, sample + 9, Gauge{0.75, first + 19ms}},
                                      Request{event + 3, sample + 11, Cue{2}}, Request{event + 4, sample + 20, Cue{3}}};
        Schedule schedule;
        for (int pass = 0; pass < 2; ++pass) {
            MNE_VERIFY(schedule.armByOperator(first, 10ms, 8ms));
            for (std::size_t k = 0; k < requests.size(); ++k) {
                const auto due = first + 10ms * static_cast<int>(k);
                MNE_VERIFY(schedule.nextRequest() == due);
                const auto frame = schedule.submit(first + offsets[k], Source::Ready, requests[k]);
                MNE_COMPARE(frame.index, k);
                MNE_VERIFY(frame.requested == due);
                MNE_COMPARE(frame.submitted, first + offsets[k]);
                MNE_COMPARE(frame.status, expected[k]);
                MNE_COMPARE(frame.event, requests[k].event);
                MNE_COMPARE(frame.sample, requests[k].sample);
                if (expected[k] == Status::Missed) {
                    MNE_VERIFY(blank(frame));
                } else if (const auto* gauge = std::get_if<Gauge>(&requests[k].visual)) {
                    MNE_VERIFY(std::holds_alternative<Gauge>(frame.visual));
                    MNE_COMPARE(std::get<Gauge>(frame.visual).level, gauge->level);
                    MNE_COMPARE(std::get<Gauge>(frame.visual).decided, gauge->decided);
                } else {
                    MNE_VERIFY(std::holds_alternative<Cue>(frame.visual));
                    MNE_COMPARE(std::get<Cue>(frame.visual).code, std::get<Cue>(requests[k].visual).code);
                }
            }
            MNE_VERIFY(!schedule.nextRequest());
            MNE_VERIFY(!schedule.captureResponse(first + 50ms, 1, sample + 21));
            MNE_VERIFY(blank(schedule.submit(first + 51ms, Source::Ready, requests.back())));
        }
    }

    void responses()
    {
        Schedule schedule;
        MNE_VERIFY(schedule.armByOperator(first, 10ms, 8ms));
        MNE_VERIFY(!schedule.captureResponse(first, 1, sample));
        MNE_VERIFY(!blank(schedule.submit(first + 2ms, Source::Ready, cue)));
        MNE_VERIFY(!schedule.captureResponse(first + 1ms, 1, sample));
        MNE_VERIFY(!schedule.captureResponse(first + 3ms, 0, sample));
        MNE_VERIFY(!schedule.captureResponse(first + 4ms, 1, sample - 1));
        const auto response = schedule.captureResponse(first + 5ms, 42, sample + 3);
        MNE_VERIFY(response);
        MNE_COMPARE(response->frame, 0ULL);
        MNE_COMPARE(response->event, event);
        MNE_COMPARE(response->frame_sample, sample);
        MNE_COMPARE(response->code, 42U);
        MNE_COMPARE(response->sample, sample + 3);
        MNE_COMPARE(response->captured, first + 5ms);
        MNE_VERIFY(!schedule.captureResponse(first + 6ms, 42, sample + 4));
        MNE_VERIFY(!blank(schedule.submit(first + 10ms, Source::Ready, {event + 1, sample + 5, Cue{8}})));
        MNE_VERIFY(!schedule.captureResponse(first + 20ms, 1, sample + 7));
        MNE_VERIFY(!blank(schedule.submit(first + 20ms, Source::Ready, {event + 2, sample + 8, Cue{9}})));
        const auto next = schedule.captureResponse(first + 20ms, 2, sample + 8);
        MNE_VERIFY(next);
        MNE_COMPARE(next->frame, 2ULL);
        MNE_COMPARE(next->event, event + 2);
    }

    void faultsBlankUntilRearmed()
    {
        const auto check = [](Source source, const Request& request, Status expected) {
            Schedule schedule;
            MNE_VERIFY(schedule.armByOperator(first, 10ms, 10ms));
            MNE_VERIFY(!blank(schedule.submit(first, Source::Ready, {event, sample, Gauge{1.0, first}})));
            const auto fault = schedule.submit(first + 10ms + 1ns, source, request);
            MNE_COMPARE(fault.status, expected);
            MNE_VERIFY(blank(fault));
            MNE_VERIFY(!schedule.captureResponse(first + 11ms, 1, sample + 8));
            const auto recovered = schedule.submit(first + 20ms, Source::Ready, cue);
            MNE_VERIFY(blank(recovered));
            MNE_COMPARE(recovered.status, Status::Disarmed);
        };
        check(Source::Lost, {}, Status::Lost);
        check(Source::Gap, cue, Status::Gap);
        check(Source::Invalid, cue, Status::Invalid);
        check(Source::Ready, {event, sample, Gauge{1.0, first}}, Status::Stale);
        check(Source::Ready, {event, sample, Gauge{0.5, first + 11ms}}, Status::Invalid);
        for (double level : {-0.1, 1.1, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            check(Source::Ready, {event, sample, Gauge{level, first + 10ms}}, Status::Invalid);
        }
        check(Source::Ready, {0, sample, Cue{1}}, Status::Invalid);
        check(Source::Ready, {event, sample - 1, Cue{1}}, Status::Invalid);
        check(Source::Ready, {event, sample, Cue{0}}, Status::Invalid);
        check(Source::Ready, {event, sample, {}}, Status::Invalid);
    }

    void operatorAndStop()
    {
        Schedule schedule;
        MNE_VERIFY(blank(schedule.submit(first, Source::Ready, cue)));
        MNE_VERIFY(!schedule.armByOperator(first, 0ns, 1ms));
        MNE_VERIFY(!schedule.armByOperator(first, 1ms, 0ns));
        MNE_VERIFY(!schedule.armByOperator(Schedule::Time::max(), 1ms, 1ms));
        MNE_VERIFY(schedule.armByOperator(first, 10ms, 10ms));
        MNE_VERIFY(blank(schedule.submit(first - 1ns, Source::Ready, cue)));
        MNE_VERIFY(schedule.armByOperator(first, 10ms, 10ms));
        MNE_VERIFY(!blank(schedule.submit(first, Source::Ready, cue)));
        const auto stopped = schedule.stop(first + 1ms);
        MNE_COMPARE(stopped.status, Status::Stopped);
        MNE_VERIFY(blank(stopped));
        MNE_VERIFY(!stopped.requested);
        MNE_COMPARE(stopped.submitted, first + 1ms);
        MNE_VERIFY(!schedule.captureResponse(first + 2ms, 1, sample));
        MNE_VERIFY(blank(schedule.submit(first + 10ms, Source::Ready, cue)));
    }
};

MNE_TEST_MAIN(TestScanFrames, MNE_TEST(replay), MNE_TEST(responses), MNE_TEST(faultsBlankUntilRearmed), MNE_TEST(operatorAndStop))
