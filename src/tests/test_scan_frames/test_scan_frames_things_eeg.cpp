//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan_frames_things_eeg.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline Scan replay of the THINGS-EEG RSVP event table, without images, display or hardware.
 *
 * Grootswagers et al. (2022), doi:10.1038/s41597-021-01102-7. Numeric columns from the CC0 event table
 * of OpenNeuro ds003825 v1.2.0, sub-02. Only the image onset samples are recorded trigger evidence here.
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
#include <mne/math/math_global.h>
#include <mne/ml/decoding/image_retrieval_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <bitset>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <variant>
#include <vector>

using namespace mne;
using namespace std::chrono_literals;

namespace
{
using Schedule = ScanFrameSchedule;
using Correlation = ScanFrameCorrelation;
using Time = Schedule::Time;
using Milliseconds = std::chrono::milliseconds;

struct Trial
{
    int object, position, sequence, exemplar, validation, target, response;
    std::int64_t onset;
};

// The schedule uses a fixed grid. The acquisition clock retains the original trigger jitter and breaks.
constexpr int mainImages = 1854 * 12;
constexpr auto slot = 50ms;
} // namespace

class TestThingsEeg
{
public:
    void missedOffsetBlanksTarget()
    {
        Schedule schedule;
        const Time start{1s};
        MNE_VERIFY(schedule.armByOperator(start, slot, slot));
        const auto onset = schedule.submit(start, Schedule::Source::Ready, {1, 1000, Schedule::Rsvp{0, true}});
        MNE_COMPARE(onset.status, Schedule::Status::OnTime);
        const auto missed = schedule.submit(start + 100ms, Schedule::Source::Ready, {2, 1050, Schedule::Rsvp{std::nullopt, true}});
        MNE_COMPARE(missed.status, Schedule::Status::Missed);
        MNE_VERIFY(std::holds_alternative<std::monostate>(missed.visual));
        MNE_VERIFY(!schedule.nextRequest());
        MNE_VERIFY(!schedule.captureResponse(start + 101ms, 1, 1101));
    }

    void heldOutImageRetrieval()
    {
        // Synthetic scores only. As for Rsvp::image below, different exemplars of one concept have distinct IDs.
        constexpr std::uint32_t training[]{0, 7, 0};
        constexpr std::uint32_t test[]{4, 2, 6, 1, 5, 3, 4, 1};
        constexpr std::uint32_t candidates[]{4, 1, 6, 3, 5, 2};
        // Each line is one column. Trials 2–7 all order images 1 through 6, either by tie or by decreasing
        // score. The first trial puts 4 first; the last puts only 6 above 1.
        constexpr double scores[]{
            9, 1, 6, 3, 5, 2,
            0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0,
            -4, -1, -6, -3, -5, -2,
            -4, -1, -6, -3, -5, -2,
            -4, -1, -6, -3, -5, -2,
            0, 2, 3, 1, 0, 1};
        const MatrixView<const double> similarities(scores, 6, 8);
        const auto result = detail::evaluate_image_retrieval(training, test, candidates, similarities, 5);
        MNE_VERIFY(result);
        MNE_COMPARE(result->candidateCount, 6U);
        MNE_COMPARE(result->k, 5U);
        MNE_COMPARE(result->ranks, (std::vector<std::size_t>{1, 2, 6, 1, 5, 3, 4, 2}));
        MNE_COMPARE(result->medianRank, 2.5);
        MNE_COMPARE(result->top1, 2.0 / 8.0);
        MNE_COMPARE(result->topK, 7.0 / 8.0);
        MNE_COMPARE(result->chanceTop1, 1.0 / 6.0);
        MNE_COMPARE(result->chanceTopK, 5.0 / 6.0);

        const auto topTwo = detail::evaluate_image_retrieval(training, test, candidates, similarities, 2);
        MNE_VERIFY(topTwo);
        MNE_COMPARE(topTwo->topK, 4.0 / 8.0);
    }

    void invalidImageRetrieval()
    {
        using detail::evaluate_image_retrieval;
        constexpr std::uint32_t training[]{0, 1}, test[]{3, 2, 3}, candidates[]{2, 3};
        constexpr std::uint32_t leaked[]{0, 1, 3}, missing[]{2, 4};
        double scores[9]{};
        const MatrixView<const double> similarities(scores, 2, 3);
        const auto valid = evaluate_image_retrieval(training, test, candidates, similarities, 1);
        MNE_VERIFY(valid);
        MNE_COMPARE(valid->topK, 1.0 / 3.0);
        MNE_COMPARE(valid->medianRank, 2.0);
        MNE_VERIFY(!evaluate_image_retrieval(leaked, test, candidates, similarities, 1));
        MNE_VERIFY(!evaluate_image_retrieval(training, test, test, MatrixView<const double>(scores, 3, 3), 1));
        MNE_VERIFY(!evaluate_image_retrieval(training, test, missing, similarities, 1));
        MNE_VERIFY(!evaluate_image_retrieval({}, test, candidates, similarities, 1));
        MNE_VERIFY(!evaluate_image_retrieval(training, {}, candidates, MatrixView<const double>(scores, 2, 0), 1));
        MNE_VERIFY(!evaluate_image_retrieval(training, test, candidates, MatrixView<const double>(scores, 3, 2), 1));
        MNE_VERIFY(!evaluate_image_retrieval(training, test, candidates, similarities, 0));
        MNE_VERIFY(!evaluate_image_retrieval(training, test, candidates, similarities, 3));
        scores[4] = std::numeric_limits<double>::infinity();
        MNE_VERIFY(!evaluate_image_retrieval(training, test, candidates, similarities, 1));
        scores[4] = 0.0;
        scores[5] = std::numeric_limits<double>::quiet_NaN();
        MNE_VERIFY(!evaluate_image_retrieval(training, test, candidates, similarities, 1));
    }

    void replaySession()
    {
        std::ifstream input(THINGS_EEG_EVENTS);
        std::string header;
        MNE_VERIFY(std::getline(input, header));
        MNE_COMPARE(header, std::string("objectnumber\tpresentationnumber\tsequencenumber\tstimnumber\tteststimnumber\tistarget\tresponse\tsample"));

        ClockModel clock;
        clock.sfreq = 1000.0;
        ScanEventLog log(1);
        Schedule schedule;
        Correlation pending(1);
        std::bitset<mainImages> seen;
        std::array<int, 200> repetitions{};
        std::int64_t last = -1;
        int targets = 0, responses = 0, shifted = 0;
        for (int sequence = 0; sequence < 84; ++sequence) {
            const bool validation = sequence >= 72;
            const int length = validation ? 200 : 309;
            std::bitset<1854> concepts;
            Time start;
            for (int i = 0; i < length; ++i) {
                Trial trial{};
                MNE_VERIFY(input >> trial.object >> trial.position >> trial.sequence >> trial.exemplar >> trial.validation >> trial.target >> trial.response >> trial.onset);
                MNE_COMPARE(trial.sequence, sequence);
                MNE_COMPARE(trial.position, i);
                MNE_VERIFY(trial.onset > last && (trial.target == 0 || trial.target == 1) && (trial.response == 0 || trial.response == 1));
                last = trial.onset;
                if (i == 0) {
                    start = Time{Milliseconds{trial.onset}};
                    MNE_VERIFY(!schedule.nextRequest());
                    MNE_VERIFY(schedule.armByOperator(start, slot, slot));
                }
                const int identity = validation ? trial.validation : trial.object;
                MNE_VERIFY(identity >= 0 && identity < (validation ? 200 : 1854));
                MNE_VERIFY(!concepts.test(identity));
                concepts.set(identity);
                if (validation) {
                    MNE_VERIFY(trial.object == -1 && trial.exemplar == -1);
                    ++repetitions[identity];
                } else {
                    MNE_VERIFY(trial.validation == -1 && trial.exemplar >= 0 && trial.exemplar < 12);
                    seen.set(12 * trial.object + trial.exemplar);
                }
                const auto image = static_cast<std::uint32_t>(validation ? mainImages + identity : 12 * identity + trial.exemplar);
                const auto due = start + 100ms * i;
                const auto delta = Time{Milliseconds{trial.onset}} - due;
                MNE_VERIFY(delta >= -1ms && delta <= 1ms);
                shifted += delta != 0ns ? 1 : 0;
                targets += trial.target;

                for (int phase = 0; phase < 2; ++phase) {
                    const auto requested = due + phase * slot;
                    const auto sample = trial.onset + phase * slot.count();
                    const bool visible = phase == 0;
                    const Schedule::Rsvp visual{visible ? std::optional{image} : std::nullopt, trial.target != 0};
                    ScanEvent entry;
                    entry.kind = visible ? "trigger" : "marker";
                    entry.sample = sample;
                    entry.sequence = log.append(entry);
                    const auto frame = schedule.submit(requested, Schedule::Source::Ready, {entry.sequence, sample, visual});
                    MNE_VERIFY(pending.add(entry, frame, {"EEG", clock}));
                    if (visible) {
                        const StreamEvent trigger{static_cast<std::uint64_t>(trial.onset), 0, 1};
                        MNE_VERIFY(pending.observe(entry.sequence, Correlation::Kind::Trigger, {"EEG", {}, {}, trigger, "E1"}));
                        if (trial.response) {
                            // BIDS marks the response row, not an exact button sample. Inject a test press within it.
                            const auto press = schedule.captureResponse(requested + 25ms, 1, sample + 25);
                            MNE_VERIFY(press && pending.respond(*press));
                            MNE_VERIFY(!schedule.captureResponse(requested + 26ms, 1, sample + 26));
                        }
                    }
                    const auto result = pending.takeNext();
                    MNE_VERIFY(result && !pending.takeNext());
                    MNE_COMPARE(result->frame.status, Schedule::Status::OnTime);
                    MNE_COMPARE(result->frame.index, static_cast<std::uint64_t>(2 * i + phase));
                    MNE_VERIFY(result->frame.requested == requested && result->estimatedSampleTime() == requested + delta);
                    MNE_VERIFY(!result->presented && !result->measured);
                    const auto* replay = std::get_if<Schedule::Rsvp>(&result->frame.visual);
                    MNE_VERIFY(replay && replay->image == visual.image && replay->target == (trial.target != 0));
                    MNE_VERIFY(result->trigger.has_value() == visible);
                    if (visible) {
                        MNE_VERIFY(result->trigger->streamEvent && result->trigger->streamEvent->sample == static_cast<std::uint64_t>(trial.onset));
                    }
                    if (result->response) {
                        MNE_VERIFY(visible && trial.response && result->response->event == entry.sequence && result->response->sample == trial.onset + 25);
                        ++responses;
                    }
                }
            }
            const auto stopped = schedule.stop(start + 100ms * length);
            MNE_VERIFY(std::holds_alternative<std::monostate>(stopped.visual));
        }
        MNE_VERIFY((input >> std::ws).eof());
        MNE_VERIFY(seen.all());
        for (const int count : repetitions) {
            MNE_COMPARE(count, 12);
        }
        MNE_COMPARE(shifted, 9395);
        MNE_COMPARE(targets, 336);
        MNE_COMPARE(responses, 334);
    }
};

MNE_TEST_MAIN(TestThingsEeg, MNE_TEST(replaySession), MNE_TEST(missedOffsetBlanksTarget), MNE_TEST(heldOutImageRetrieval), MNE_TEST(invalidImageRetrieval))
