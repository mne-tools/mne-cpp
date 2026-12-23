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
#include "scan_event_log.h"
#include "scan_frame_correlation.h"
#include "scan_frame_schedule.h"
#include <mne/acq/clock_model.h>
#include <mne/acq/sample_block.h>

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
using Correlation = ScanFrameCorrelation;
using Kind = Correlation::Kind;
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

    void correlateOnce()
    {
        ScanEventLog log;
        ScanEvent entry;
        entry.time = "2026-12-01T00:00:00.000Z";
        entry.kind = "marker";
        for (int k = 0; k < 3; ++k) {
            entry.sample = sample + 10 * k;
            log.append(entry);
        }
        const auto events = log.since(0);
        MNE_COMPARE(events.size(), 3U);
        for (int pass = 0; pass < 2; ++pass) {
            Schedule schedule;
            Correlation pending(2);
            MNE_VERIFY(schedule.armByOperator(first, 10ms, 8ms));
            const auto one = schedule.submit(first + 2ms, Source::Ready, {events[0].sequence, sample, Cue{7}});
            const auto response = schedule.captureResponse(first + 8ms, 42, sample + 6);
            MNE_VERIFY(response);
            const auto two = schedule.submit(first + 10ms, Source::Ready, {events[1].sequence, sample + 10, Cue{7}});
            const auto three = schedule.submit(first + 30ms, Source::Ready, {events[2].sequence, sample + 20, Cue{7}});
            MNE_VERIFY(!pending.add(events[1], one, {"ref"}));
            MNE_VERIFY(pending.add(events[0], one, {"ref", {}, 0.0, 12.5}));
            MNE_VERIFY(!pending.add(events[0], one, {"ref"}));
            MNE_VERIFY(pending.add(events[1], two, {"ref"}));
            MNE_VERIFY(!pending.add(events[2], three, {"ref"}));

            // Evidence for the first slot arrives after the second. Repeated codes are not identities.
            MNE_VERIFY(pending.observe(two.event, Kind::Marker, {"lsl:b", 0ns, 1.0, {}, "second"}));
            MNE_VERIFY(pending.observe(one.event, Kind::Marker, {"lsl:a", 123ns, 4.5, {}, "first"}));
            MNE_VERIFY(!pending.observe(one.event, Kind::Marker, {"lsl:b", 3ns}));
            MNE_VERIFY(pending.observe(one.event, Kind::Trigger, {"device", 500ns, 2.0, StreamEvent{9007199254740993ULL, 3, 7}}));
            MNE_VERIFY(pending.observe(one.event, Kind::Presented, {"swap", 800ns, 17.0}));
            MNE_VERIFY(pending.observe(one.event, Kind::Measured, {"sensor", 90ns, 6.0}));
            MNE_VERIFY(!pending.observe(one.event, Kind::Measured, {"sensor", 91ns, 5.0}));
            auto wrong = *response;
            wrong.event = two.event;
            MNE_VERIFY(!pending.respond(wrong));
            MNE_VERIFY(pending.respond(*response, 8.25));
            MNE_VERIFY(!pending.respond(*response, 99.0));

            const auto a = pending.takeNext();
            MNE_VERIFY(a && a->response && a->trigger && a->trigger->streamEvent && a->marker && a->presented && a->measured);
            MNE_COMPARE(a->frame.event, events[0].sequence);
            MNE_COMPARE(a->frame.sample, sample);
            MNE_COMPARE(a->frame.status, Status::Late);
            MNE_VERIFY(a->frame.requested == first && a->frame.submitted == first + 2ms);
            MNE_VERIFY(a->timing.requestedUncertaintyNs == 0.0 && a->timing.submittedUncertaintyNs == 12.5);
            MNE_VERIFY(a->response->frame == a->frame.index && a->response->event == one.event && a->response->frame_sample == sample);
            MNE_VERIFY(a->response->sample == sample + 6 && a->response->code == 42 && a->response->captured == first + 8ms && a->responseUncertaintyNs == 8.25);
            MNE_VERIFY(a->trigger->domain == "device" && a->trigger->time == 500ns && a->trigger->uncertaintyNs == 2.0);
            MNE_VERIFY(a->trigger->streamEvent->sample == 9007199254740993ULL && a->trigger->streamEvent->code == 7 && a->trigger->streamEvent->duration == 3);
            MNE_VERIFY(a->marker->domain == "lsl:a" && a->marker->time == 123ns && a->marker->label == "first" && a->marker->uncertaintyNs == 4.5);
            MNE_VERIFY(a->presented->domain == "swap" && a->presented->time == 800ns && a->presented->uncertaintyNs == 17.0);
            MNE_VERIFY(a->measured->domain == "sensor" && a->measured->time == 90ns && a->measured->uncertaintyNs == 6.0);
            MNE_VERIFY(!pending.observe(one.event, Kind::Trigger, {"device", 501ns}));
            MNE_VERIFY(!pending.respond(*response));
            MNE_VERIFY(!pending.add(events[0], one, {"ref"}));
            MNE_VERIFY(pending.add(events[2], three, {"ref"}));
            const auto b = pending.takeNext();
            MNE_VERIFY(b && b->frame.event == two.event && b->marker && b->marker->time == 0ns && b->marker->label == "second");
            MNE_VERIFY(!b->trigger && !b->response && !b->responseUncertaintyNs && !b->presented && !b->measured && !b->estimatedSampleTime());
            const auto c = pending.takeNext();
            MNE_VERIFY(c && c->frame.status == Status::Missed && blank(c->frame) && c->frame.requested == first + 20ms && c->frame.submitted == first + 30ms);
            MNE_VERIFY(!c->marker && !c->presented && !c->measured && !c->timing.submittedUncertaintyNs);
            MNE_VERIFY(!pending.takeNext());
            MNE_VERIFY(!pending.add(events[2], three, {"ref"}));
        }
    }

    void sampleClockDiscontinuity()
    {
        ClockModel clock;
        clock.sfreq = 1000;
        clock.rateCorrection = 1.0001;
        clock.anchorSample = sample - 10001;
        clock.anchorHostNs = first.time_since_epoch().count() - 10000000000LL;
        clock.pipelineDelayNs = 250000;
        clock.uncertaintyNs = 27.5;
        clock.source = ClockSource::Device;
        Schedule schedule;
        Correlation pending(3);
        ScanEvent entry;
        entry.sequence = event;
        entry.sample = sample;
        MNE_VERIFY(schedule.armByOperator(first, 10ms, 8ms));
        MNE_VERIFY(pending.add(entry, schedule.submit(first, Source::Ready, cue), {"ref:1", clock}));
        ++entry.sequence;
        const auto gap = schedule.submit(first + 10ms, Source::Gap, {entry.sequence, sample, Cue{7}});
        MNE_VERIFY(pending.add(entry, gap, {"ref:1", clock}));

        // Restart with both sample and slot numbers reset. A new host anchor is not a continuation.
        ++entry.sequence;
        entry.sample = 0;
        clock.anchorSample = 0;
        clock.anchorHostNs = first.time_since_epoch().count() + 1000000000;
        clock.uncertaintyNs = 500;
        MNE_VERIFY(schedule.armByOperator(first + 1s, 10ms, 8ms));
        const auto restarted = schedule.submit(first + 1s, Source::Ready, {entry.sequence, 0, Cue{7}});
        MNE_VERIFY(pending.add(entry, restarted, {"ref:2", clock}));
        MNE_VERIFY(pending.observe(event, Kind::Trigger, {"ref:1", {}, {}, StreamEvent{sample, 0, 7}}));
        const auto a = pending.takeNext();
        // 10001 samples / (1000 Hz * 1.0001) = 10 s, not 10.001 s; subtract the input pipeline delay.
        MNE_VERIFY(a && a->estimatedSampleTime() == first - 250us && a->timing.sampleClock && a->timing.sampleClock->uncertaintyNs == 27.5);
        MNE_VERIFY(a->frame.event == event && a->timing.referenceDomain == "ref:1" && a->trigger && !a->trigger->time && !a->trigger->uncertaintyNs);
        const auto b = pending.takeNext();
        MNE_VERIFY(b && b->frame.status == Status::Gap && !b->estimatedSampleTime() && !b->measured);
        const auto c = pending.takeNext();
        MNE_VERIFY(c && c->frame.index == 0 && c->frame.sample == 0 && c->timing.referenceDomain == "ref:2" && !c->trigger && !c->measured);
        MNE_VERIFY(c->estimatedSampleTime() == first + 1s - 250us && c->timing.sampleClock && c->timing.sampleClock->uncertaintyNs == 500);
    }

    void invalidEvidence()
    {
        Correlation pending(1);
        Schedule schedule;
        ScanEvent entry;
        entry.sequence = event;
        entry.sample = sample + 1;
        MNE_VERIFY(schedule.armByOperator(first, 10ms, 8ms));
        const auto frame = schedule.submit(first, Source::Ready, cue);
        MNE_VERIFY(!pending.add(entry, frame, {"ref"}));
        entry.sample = sample;
        MNE_VERIFY(!pending.add(entry, frame, {"ref", {}, -1.0}));
        MNE_VERIFY(pending.add(entry, frame, {"ref", ClockModel{}}));
        MNE_VERIFY(!pending.observe(event, Kind::Marker, {"", 1ns}));
        MNE_VERIFY(!pending.observe(event, Kind::Measured, {"sensor"}));
        MNE_VERIFY(!pending.observe(event, Kind::Measured, {"sensor", 1ns, std::numeric_limits<double>::quiet_NaN()}));
        MNE_VERIFY(!pending.observe(event + 1, Kind::Trigger, {"device", 10ns}));
        auto record = pending.takeNext();
        MNE_VERIFY(record && record->timing.sampleClock && !record->estimatedSampleTime() && !record->measured && !record->marker);
        auto& clock = *record->timing.sampleClock;
        clock.sfreq = 1e-12;
        MNE_VERIFY(!record->estimatedSampleTime());
        clock.sfreq = 1000;
        clock.anchorHostNs = std::numeric_limits<std::int64_t>::max();
        MNE_VERIFY(!record->estimatedSampleTime());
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

MNE_TEST_MAIN(TestScanFrames, MNE_TEST(replay), MNE_TEST(responses), MNE_TEST(correlateOnce), MNE_TEST(sampleClockDiscontinuity), MNE_TEST(invalidEvidence), MNE_TEST(faultsBlankUntilRearmed), MNE_TEST(operatorAndStop))
