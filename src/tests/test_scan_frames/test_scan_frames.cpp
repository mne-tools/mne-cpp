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
#include "scan_alpha.h"
#include "scan_alpha_replay.h"
#include "scan_event_log.h"
#include "scan_frame_correlation.h"
#include "scan_frame_schedule.h"
#include <mne/acq/clock_model.h>
#include <mne/acq/sample_block.h>
#include <mne/base/cycle_clock.h>
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/command_schema.h>
#include <mne/engine/node_registry.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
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
            wrong = *response;
            wrong.captured = first + 10ms;
            MNE_VERIFY(!pending.respond(wrong)); // Late evidence is legal, late capture is not.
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
        clock.sfreq = 1000;
        clock.anchorHostNs = 6'000'000;
        clock.pipelineDelayNs = 500'000;
        clock.anchorSample = (1ULL << 53) + 1;
        record->frame.sample = clock.anchorSample - 1;
        MNE_VERIFY(record->estimatedSampleTime() == Schedule::Time{4500us});
        record->frame.sample = clock.anchorSample + 1;
        MNE_VERIFY(record->estimatedSampleTime() == Schedule::Time{6500us});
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

    void motorImagery()
    {
        using Target = Schedule::Target;
        using Cursor = Schedule::Cursor;
        Schedule schedule;
        for (auto target : {Target::Left, Target::Right}) {
            MNE_VERIFY(schedule.armByOperator(first, 10ms, 8ms));
            const auto instruction = schedule.submit(first, Source::Ready, {event, sample, target});
            MNE_VERIFY(std::get<Target>(instruction.visual) == target);
            std::uint64_t id = event;
            auto due = first;
            // Keep the instructed side fixed even when the decoder favours the opposite direction.
            for (double position : {-1.0, -0.5, 0.0, 0.5, 1.0}) {
                due += 10ms;
                const auto frame = schedule.submit(due + 2ms, Source::Ready, {++id, sample, Cursor{position, due - 6ms, target}});
                MNE_VERIFY(frame.status == Status::Late && frame.responseEnd == due + 10ms);
                const auto* cursor = std::get_if<Cursor>(&frame.visual);
                MNE_VERIFY(cursor && cursor->position == position && cursor->target == target && cursor->decided == due - 6ms);
            }
            const auto duplicate = schedule.submit(due + 10ms, Source::Ready, {id, sample, target});
            MNE_VERIFY(blank(duplicate) && duplicate.status == Status::Invalid && !duplicate.responseEnd);
            MNE_VERIFY(!schedule.nextRequest());
        }
        const auto reject = [&](Schedule::Visual visual, Status status) {
            MNE_VERIFY(schedule.armByOperator(first, 10ms, 8ms));
            const auto frame = schedule.submit(first, Source::Ready, {event, sample, visual});
            MNE_VERIFY(blank(frame) && frame.status == status && !frame.responseEnd && !schedule.nextRequest());
        };
        reject(Cursor{1, first - 8ms - 1ns}, Status::Stale);
        reject(Cursor{-1, first + 1ns}, Status::Invalid);
        reject(Cursor{}, Status::Invalid);
        reject(static_cast<Target>(42), Status::Invalid);
        reject(Cursor{0, first, static_cast<Target>(42)}, Status::Invalid);
        for (double position : {-1.01, 1.01, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            reject(Cursor{position, first}, Status::Invalid);
        }
    }

    void alphaGauge()
    {
        // Exactly one impulse per 100-sample window. All six positive alpha bins have magnitude A,
        // so P = 12 A²/100². Baseline squared amplitudes 3,3,5,5 (µV²) have mean 4 and population SD 1.
        constexpr std::array squared{3, 5, 1, 3, 4, 5, 7};
        std::array<double, 650> eeg{};
        for (std::size_t i = 0; i < squared.size(); ++i) {
            eeg[25 + 100 * i] = 1e-6 * std::sqrt(squared[i]);
        }
        auto info = std::make_shared<Info>();
        info->sfreq = 100;
        info->nchan = 1;
        info->ch_names = {"Oz"};
        auto& channel = info->chs.emplace_back();
        channel.ch_name = "Oz";
        channel.kind = FIFFV_EEG_CH;
        channel.unit = FIFF_UNIT_V;
        std::atomic<bool> ended{false};
        static std::uint64_t ticks = 0;
        ticks = 0;
        NodeRegistry nodes;
        register_scan_alpha(nodes, ended, []() noexcept MNE_NONBLOCKING { return ticks; });
        const auto sink = nodes.create("alpha_feedback", JSONObject{{"channel", "Oz"}});
        MNE_VERIFY(sink);
        const std::array inputs{SignalInfo{.channels = 1, .sfreq = 100.0, .info = info}};
        MNE_VERIFY((*sink)->prepare(inputs, 25));
        ScanEventLog log;
        ScanEvent entry;
        UtcTime replayTime{std::chrono::sys_days{2026y / 12 / 1}};
        entry.time = format_iso8601(replayTime, true);
        entry.kind = "session";
        log.append(entry); // The event number isn't the result version or frame index.
        entry.kind = "alpha";
        const auto record = [&] {
            const auto result = (*sink)->result_summary("alpha");
            MNE_VERIFY(result);
            entry.time = format_iso8601(replayTime, true);
            entry.data = *result;
            entry.sample = entry.data["sample"].to_integer(-1);
            log.append(entry);
        };
        struct RecordedSlot
        {
            Schedule::Time decided;
            Schedule::Time submitted;
            ScanAlphaReplay::Capture response;
        };
        std::array<RecordedSlot, 16> slots{};
        constexpr std::int64_t start = 9007199254740993LL;
        const auto step = static_cast<std::uint64_t>(250e6 / CycleClock::ns_per_tick());
        for (int i = 0; i < 650; i += 25) {
            ticks += step;
            replayTime += 250ms;
            const auto decision = first - 5ms + (i / 25 - 10) * 250ms;
            const std::array block{BlockView(eeg.data() + i, 1, 25, start + i, 100.0)};
            MNE_VERIFY((*sink)->process(block, {}));
            if (i >= 75) {
                record();
            }
            if (i >= 250) {
                const int index = i / 25 - 10;
                slots[index] = {decision, decision + 5ms + (index % 2) * 2ms, {log.last(), decision + 25ms, 42, entry.sample + 2}};
            }
        }
        const auto updates = log.since(1);
        MNE_COMPARE(updates.size(), 23U);
        constexpr std::array levels{0.0, 0.25, 0.5, 0.75, 1.0};
        for (int pass = 0; pass < 2; ++pass) {
            ScanAlphaReplay replay("eeg:1", "Oz");
            MNE_VERIFY(!replay.submit(updates[7], first - 5ms, first));
            MNE_VERIFY(replay.armByOperator(first - 250ms, 250ms, 10ms));
            const auto calibrating = replay.submit(updates[6], first - 255ms, first - 250ms);
            MNE_VERIFY(calibrating && blank(calibrating->frame));
            MNE_VERIFY(!replay.submit(updates[7], first - 5ms, first));
            MNE_VERIFY(replay.armByOperator(first, 250ms, 10ms));
            for (int i = 0; i < 16; ++i) {
                const auto& update = updates[7 + i];
                const auto due = first + i * 250ms;
                const auto sent = due + (i % 2) * 2ms;
                const auto last = start + 274 + 25 * i;
                const auto id = static_cast<std::uint64_t>(9 + i);
                const auto& slot = slots[i];
                const auto result = replay.submit(update, slot.decided, slot.submitted, slot.response);
                MNE_VERIFY(result && result->response && !result->presented && !result->measured && !result->estimatedSampleTime());
                const auto& frame = result->frame;
                MNE_COMPARE(result->timing.referenceDomain, "eeg:1");
                MNE_COMPARE(frame.event, id);
                MNE_COMPARE(frame.sample, last);
                MNE_COMPARE(update.data["version"].to_integer(), 8 + i);
                MNE_VERIFY(frame.requested == due && frame.submitted == sent);
                MNE_COMPARE(frame.status, i % 2 ? Status::Late : Status::OnTime);
                const auto* gauge = std::get_if<Gauge>(&frame.visual);
                MNE_VERIFY(gauge && gauge->decided == due - 5ms);
                MNE_VERIFY(std::abs(gauge->level - levels[(i + 1) / 4]) < 1e-12);
                const auto& reply = *result->response;
                MNE_VERIFY(reply.event == id && reply.frame == static_cast<std::uint64_t>(i) && reply.frame_sample == last);
                MNE_VERIFY(reply.code == 42 && reply.sample == last + 2 && reply.captured == due + 20ms);
            }
        }

        ticks += 8 * step;
        replayTime += 2s;
        record();
        ended = true;
        record();
        ended = false;
        const double artifact = std::numeric_limits<double>::quiet_NaN();
        const std::array rejected{BlockView(&artifact, 1, 1, start + 650, 100.0)};
        MNE_VERIFY((*sink)->process(rejected, {}));
        record();
        for (int i = 0; i < 275; i += 25) {
            ticks += step;
            replayTime += 250ms;
            const std::array block{BlockView(eeg.data() + i, 1, 25, start + 700 + i, 100.0)};
            MNE_VERIFY((*sink)->process(block, {}));
            if (i == 0 || i == 250) {
                record(); // Gap, then a clean decision after recalibration.
            }
        }
        const auto faults = log.since(updates.back().sequence);
        MNE_COMPARE(faults.size(), 5U);
        const auto check = [&](const ScanEvent& fault, Status expected, auto age) {
            ScanAlphaReplay replay("eeg:1", "Oz");
            MNE_VERIFY(replay.armByOperator(first, 250ms, 10ms));
            const auto valid = replay.submit(updates[7], first, first);
            MNE_VERIFY(valid && !blank(valid->frame));
            const auto due = first + 250ms;
            const auto rejectedFrame = replay.submit(fault, due - age, due, ScanAlphaReplay::Capture{fault.sequence, due + 1ms, 1, fault.sample});
            MNE_VERIFY(rejectedFrame && blank(rejectedFrame->frame) && !rejectedFrame->response);
            MNE_COMPARE(rejectedFrame->frame.status, expected);
            MNE_COMPARE(rejectedFrame->frame.event, fault.sequence);
            MNE_VERIFY(!replay.submit(faults.back(), first + 500ms, first + 500ms));
            MNE_VERIFY(replay.armByOperator(first + 500ms, 250ms, 10ms));
            const auto resumed = replay.submit(faults.back(), first + 500ms, first + 500ms, ScanAlphaReplay::Capture{fault.sequence, first + 501ms, 1, faults.back().sample});
            MNE_VERIFY(resumed && !blank(resumed->frame) && !resumed->response);
        };
        check(faults[0], Status::Stale, 0ms);
        check(faults[1], Status::Stopped, 0ms);
        check(faults[2], Status::Invalid, 0ms);
        check(faults[3], Status::Gap, 0ms);
        check(updates[8], Status::Stale, 10ms + 1ns);
        check(updates[9], Status::Gap, 0ms);
        auto bad = updates[8];
        bad.data = updates[7].data;
        bad.sample = updates[7].sample;
        check(bad, Status::Stale, 0ms);
        bad = updates[8];
        ++bad.sample;
        check(bad, Status::Invalid, 0ms);
        bad = updates[8];
        bad.data["z_score"] = nullptr;
        check(bad, Status::Invalid, 0ms);
        bad.data["z_score"] = std::numeric_limits<double>::infinity();
        check(bad, Status::Invalid, 0ms);
        bad.data = {};
        bad.sample = -1;
        check(bad, Status::Lost, 0ms);
    }

    void alphaTiming()
    {
        CommandRegistry registry;
        auto command = scan_alpha_replay_command();
        MNE_VERIFY(command.effects == EffectObserve && registry.add(command));
        auto params = command.examples.front();
        const auto example = registry.invoke(command.id, params);
        MNE_VERIFY(example && check_json_schema(*example, command.result).empty());
        MNE_VERIFY((*example)["offline"].to_bool() && (*example)["frames"][0]["level"].to_double() == 0.25);
        MNE_COMPARE((*example)["window_span_ns"].to_integer(), 990000000);
        MNE_COMPARE((*example)["processing_ns"]["p50"].to_integer(), 1000000);
        MNE_COMPARE((*example)["decision_to_submission_ns"]["p50"].to_integer(), 5000000);
        MNE_VERIFY(!example->to_object().contains("filter_delay_ns"));
        MNE_COMPARE((*example)["measurement_minus_trigger_ns"]["count"].to_integer(), 0);
        MNE_VERIFY(!(*example)["measurement_minus_trigger_ns"].to_object().contains("p50"));

        auto slot = params["slots"][0].to_object();
        auto alpha = slot["alpha"].to_object();
        const auto start = first.time_since_epoch().count();
        params["first_ns"] = start;
        params["filter_delay_ns"] = 2345;
        JSONArray slots;
        // Delays 1000..1 ns, deliberately descending. Nearest ranks are 500, 990 and 999 ns.
        for (int i = 0; i < 1000; ++i) {
            const auto sent = start + i * 250000000LL;
            const auto decided = sent - (1000 - i);
            slot["event"] = 9 + i;
            slot["sample"] = 274 + 25 * i;
            alpha["sample"] = 274 + 25 * i;
            alpha["version"] = 8 + i;
            slot["alpha"] = alpha;
            slot["processing_start_ns"] = decided - 22;
            slot["decided_ns"] = decided;
            slot["submitted_ns"] = sent;
            if (i == 998) {
                slot["presented"] = JSONObject{{"domain", "simulation"}, {"ns", sent + 3}};
                slot["measured"] = JSONObject{{"domain", "simulation"}, {"ns", sent + 7}, {"uncertainty_ns", 1.25}};
                slot["trigger"] = JSONObject{{"domain", "probe"}, {"ns", 9}};
            }
            if (i == 999) {
                slot["presented"] = JSONObject{{"domain", "swap"}, {"ns", 18}};
                slot["measured"] = JSONObject{{"domain", "probe"}, {"ns", 8}};
            }
            slots.append(slot);
        }
        params["slots"] = slots;
        const auto report = registry.invoke(command.id, params);
        MNE_VERIFY(report && check_json_schema(*report, command.result).empty());
        const auto& delays = (*report)["decision_to_submission_ns"];
        MNE_COMPARE(delays["count"].to_integer(), 1000);
        MNE_COMPARE(delays["p50"].to_integer(), 500);
        MNE_COMPARE(delays["p99"].to_integer(), 990);
        MNE_COMPARE(delays["p999"].to_integer(), 999);
        MNE_COMPARE((*report)["filter_delay_ns"].to_integer(), 2345);
        MNE_COMPARE((*report)["frames"][998]["measured"]["uncertainty_ns"].to_double(), 1.25);
        MNE_COMPARE((*report)["submission_to_presentation_ns"]["count"].to_integer(), 1);
        MNE_COMPARE((*report)["submission_to_presentation_ns"]["p50"].to_integer(), 3);
        MNE_COMPARE((*report)["presentation_to_measurement_ns"]["count"].to_integer(), 1);
        MNE_COMPARE((*report)["presentation_to_measurement_ns"]["p50"].to_integer(), 4);
        MNE_COMPARE((*report)["measurement_minus_trigger_ns"]["count"].to_integer(), 1);
        MNE_COMPARE((*report)["measurement_minus_trigger_ns"]["p50"].to_integer(), -1);

        params["slots"] = JSONArray{slots[0], slots[0]};
        MNE_VERIFY(!registry.invoke(command.id, params));
        slot = slots[0].to_object();
        slot["measured"] = JSONObject{{"domain", ""}, {"ns", 3}};
        params["slots"] = JSONArray{slot};
        MNE_VERIFY(!registry.invoke(command.id, params));
        slot = slots[0].to_object();
        slot["submitted_ns"] = start + 250000000;
        params["slots"] = JSONArray{slot};
        const auto missed = registry.invoke(command.id, params);
        MNE_VERIFY(missed && check_json_schema(*missed, command.result).empty());
        MNE_VERIFY((*missed)["missed"].to_integer() == 1 && (*missed)["blank"].to_integer() == 1 && (*missed)["frames"][0]["level"].is_null());
        MNE_COMPARE((*missed)["processing_ns"]["count"].to_integer(), 0);
        slot = slots[0].to_object();
        slot["alpha"] = JSONObject{};
        params["slots"] = JSONArray{slot};
        const auto lost = registry.invoke(command.id, params);
        MNE_VERIFY(lost && (*lost)["source_faults"].to_integer() == 1 && (*lost)["frames"][0]["status"].to_string() == "lost");
        params["slots"] = JSONArray{slot, slots[1]};
        MNE_VERIFY(!registry.invoke(command.id, params));
    }

    void responseTiming()
    {
        CommandRegistry registry;
        auto command = scan_alpha_replay_command();
        MNE_VERIFY(registry.add(command));
        auto params = command.examples.front();
        auto slot = params["slots"][0].to_object();
        constexpr std::int64_t streamSample = 9007199254740993LL;
        slot["trigger"] = JSONObject{{"domain", "device"}, {"ns", 15}, {"code", 7}, {"stream_sample", streamSample}};
        slot["marker"] = JSONObject{{"domain", "lsl"}, {"ns", 24}, {"label", "alpha"}, {"stream_sample", 1042}};
        slot["measured"] = JSONObject{{"domain", "simulation"}, {"ns", 20000000}};
        JSONObject response{{"event", 9}, {"sample", 275}, {"captured_ns", 15000000}, {"code", 2}, {"uncertainty_ns", 1.25}};
        const auto run = [&] {
            slot["response"] = response;
            params["slots"] = JSONArray{slot};
            return registry.invoke(command.id, params);
        };
        const auto report = run();
        MNE_VERIFY(report && check_json_schema(*report, command.result).empty());
        const auto& row = (*report)["frames"][0];
        MNE_COMPARE(row["trigger"]["stream_sample"].to_integer(), streamSample);
        MNE_COMPARE(row["marker"]["label"].to_string(), "alpha");
        MNE_VERIFY(row["response"] == JSONValue(response));
        MNE_COMPARE((*report)["capture_minus_measurement_ns"]["p50"].to_integer(), -5000000);
        slot["measured"] = JSONObject{{"domain", "diode"}, {"ns", 1}};
        const auto separate = run();
        MNE_VERIFY(separate && (*separate)["capture_minus_measurement_ns"]["count"].to_integer() == 0);
        response["event"] = 10;
        MNE_VERIFY(!run());
        response["event"] = 9;
        response["sample"] = 273;
        MNE_VERIFY(!run());
        response["sample"] = 275;
        response["captured_ns"] = 260000000;
        MNE_VERIFY(!run());
        response["captured_ns"] = 259999999;
        MNE_VERIFY(run());
        response["code"] = 0;
        MNE_VERIFY(!run());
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

MNE_TEST_MAIN(TestScanFrames, MNE_TEST(replay), MNE_TEST(responses), MNE_TEST(correlateOnce), MNE_TEST(sampleClockDiscontinuity), MNE_TEST(invalidEvidence), MNE_TEST(faultsBlankUntilRearmed), MNE_TEST(motorImagery), MNE_TEST(alphaGauge), MNE_TEST(alphaTiming), MNE_TEST(responseTiming), MNE_TEST(operatorAndStop))
