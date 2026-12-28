//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_core_annotation_event_utils.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for Annotation / Event conversion utility functions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/core/annotation_event_utils.h>
#include <mne/core/annotations.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <limits>
#include <map>
#include <string>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
/**
 * Tests for annotations_from_events, events_from_annotations, and count_annotations.
 */
class TestCoreAnnotationEventUtils
{
public:
    void testAnnotationsFromEvents();
    void testAnnotationsFromEventsWithMap();
    void testEventsFromAnnotations();
    void testEventsFromAnnotationsWithMap();
    void testRoundTrip();
    void testRoundTripAnnotations();
    void testCountAnnotations();
    void testEmptyInputs();
    void testFirstSampleOffset();
};

//=============================================================================================================

void TestCoreAnnotationEventUtils::testAnnotationsFromEvents()
{
    // 3 events at samples 0, 100, 200 with event ids 1, 2, 3
    constexpr std::array values{0, 100, 200, 0, 0, 0, 1, 2, 3};
    const MatrixView<const int> events(values.data(), 3, 3);

    const double sfreq = 100.0;
    Annotations annot = annotations_from_events(events, sfreq);

    MNE_COMPARE(annot.size(), std::size_t{3});

    // Check onsets
    MNE_COMPARE(annot[0].onset, 0.0);
    MNE_COMPARE(annot[1].onset, 1.0);
    MNE_COMPARE(annot[2].onset, 2.0);

    // Check durations are zero
    MNE_COMPARE(annot[0].duration, 0.0);
    MNE_COMPARE(annot[1].duration, 0.0);
    MNE_COMPARE(annot[2].duration, 0.0);

    // Without a map, descriptions should be the event id as string
    MNE_COMPARE(annot[0].description, std::string("1"));
    MNE_COMPARE(annot[1].description, std::string("2"));
    MNE_COMPARE(annot[2].description, std::string("3"));
}

//=============================================================================================================

void TestCoreAnnotationEventUtils::testAnnotationsFromEventsWithMap()
{
    constexpr std::array values{0, 100, 200, 0, 0, 0, 1, 2, 3};
    const MatrixView<const int> events(values.data(), 3, 3);

    std::map<int, std::string> descMap;
    descMap[1] = "auditory/left";
    descMap[2] = "auditory/right";
    // event id 3 not in map -> should fall back to "3"

    const double sfreq = 100.0;
    Annotations annot = annotations_from_events(events, sfreq, descMap);

    MNE_COMPARE(annot.size(), std::size_t{3});
    MNE_COMPARE(annot[0].description, std::string("auditory/left"));
    MNE_COMPARE(annot[1].description, std::string("auditory/right"));
    MNE_COMPARE(annot[2].description, std::string("3"));
}

//=============================================================================================================

void TestCoreAnnotationEventUtils::testEventsFromAnnotations()
{
    Annotations annot;
    annot.append(0.0, 0.0, "1");
    annot.append(0.996, 0.125, "2"); // 99.6 samples rounds to 100; duration adds no second event.
    annot.append(2.0, 0.0, "3");

    const double sfreq = 100.0;
    const auto events = events_from_annotations(annot, sfreq);

    MNE_COMPARE(events.extent(0), std::size_t{3});
    MNE_COMPARE(events.extent(1), std::size_t{3});

    // Check samples
    MNE_COMPARE((events[0, 0]), 0);
    MNE_COMPARE((events[1, 0]), 100);
    MNE_COMPARE((events[2, 0]), 200);

    // "before" column should be 0
    MNE_COMPARE((events[0, 1]), 0);
    MNE_COMPARE((events[1, 1]), 0);
    MNE_COMPARE((events[2, 1]), 0);

    // event ids parsed from description strings
    MNE_COMPARE((events[0, 2]), 1);
    MNE_COMPARE((events[1, 2]), 2);
    MNE_COMPARE((events[2, 2]), 3);
}

//=============================================================================================================

void TestCoreAnnotationEventUtils::testEventsFromAnnotationsWithMap()
{
    Annotations annot;
    annot.append(0.0, 0.0, "auditory/left");
    annot.append(1.0, 0.0, "auditory/right");
    annot.append(2.0, 0.0, "visual");

    std::map<std::string, int, std::less<>> eventIds;
    eventIds["auditory/left"] = 1;
    eventIds["auditory/right"] = 2;
    // "visual" not in map and not parseable as int -> event_id = 0

    const double sfreq = 100.0;
    const auto events = events_from_annotations(annot, sfreq, eventIds);

    MNE_COMPARE(events.extent(0), std::size_t{3});
    MNE_COMPARE((events[0, 2]), 1);
    MNE_COMPARE((events[1, 2]), 2);
    MNE_COMPARE((events[2, 2]), 0);
}

//=============================================================================================================

void TestCoreAnnotationEventUtils::testRoundTrip()
{
    // MNE-Python 1.13.2: annotations_from_events, then events_from_annotations on a RawArray.
    constexpr double sfreq = 250.5;
    constexpr int firstSample = 12900;
    constexpr std::array values{12901, 12941, 13026, 13103, 6, 17, 42, 17, 17, 42, 17, 7};
    const MatrixView<const int> original(values.data(), 4, 3);
    const auto annot = annotations_from_events(original, sfreq, {{17, "left"}, {42, "right"}, {7, "tone"}}, firstSample);
    constexpr std::array onsets{0.003992015968063872, 0.16367265469061876, 0.5029940119760479, 0.810379241516966};
    MNE_COMPARE(annot.size(), onsets.size());
    for (std::size_t i = 0; i < onsets.size(); ++i) {
        MNE_COMPARE(annot[i].onset, onsets[i]);
    }

    const auto recovered = events_from_annotations(annot, sfreq, {{"left", 17}, {"right", 42}, {"tone", 7}}, firstSample);
    constexpr std::array expected{12901, 12941, 13026, 13103, 0, 0, 0, 0, 17, 42, 17, 7};
    MNE_COMPARE(recovered.extent(0), original.extent(0));
    MNE_COMPARE(recovered.extent(1), original.extent(1));
    for (std::size_t i = 0; i < expected.size(); ++i) {
        MNE_COMPARE(recovered.data_handle()[i], expected[i]);
    }
}

//=============================================================================================================

void TestCoreAnnotationEventUtils::testRoundTripAnnotations()
{
    // annotations -> events -> annotations
    Annotations original;
    original.append(0.0, 0.0, "5");
    original.append(0.5, 0.0, "10");
    original.append(1.0, 0.0, "15");

    const double sfreq = 1000.0;

    const auto events = events_from_annotations(original, sfreq);
    Annotations recovered = annotations_from_events(events, sfreq);

    MNE_COMPARE(recovered.size(), original.size());
    for (std::size_t i = 0; i < original.size(); ++i) {
        MNE_VERIFY(std::abs(recovered[i].onset - original[i].onset) < 1e-9);
        MNE_COMPARE(recovered[i].description, original[i].description);
    }
}

//=============================================================================================================

void TestCoreAnnotationEventUtils::testCountAnnotations()
{
    Annotations annot;
    annot.append(0.0, 0.0, "BAD");
    annot.append(1.0, 0.0, "stimulus");
    annot.append(2.0, 0.0, "BAD");
    annot.append(3.0, 0.0, "stimulus");
    annot.append(4.0, 0.0, "BAD");
    annot.append(5.0, 0.0, "response");

    const auto counts = count_annotations(annot);

    MNE_COMPARE(counts.size(), std::size_t{3});
    MNE_COMPARE(counts.at("BAD"), 3);
    MNE_COMPARE(counts.at("stimulus"), 2);
    MNE_COMPARE(counts.at("response"), 1);
}

//=============================================================================================================

void TestCoreAnnotationEventUtils::testEmptyInputs()
{
    // Empty events
    const Matrix<int> emptyEvents(0, 3);
    Annotations annot = annotations_from_events(emptyEvents, 100.0);
    MNE_VERIFY(annot.empty());

    const Matrix<int> missingIds(2, 2);
    MNE_VERIFY(annotations_from_events(missingIds, 100.0).empty());

    // Empty annotations
    Annotations emptyAnnot;
    const auto events = events_from_annotations(emptyAnnot, 100.0);
    MNE_COMPARE(events.extent(0), std::size_t{0});
    MNE_COMPARE(events.extent(1), std::size_t{3});

    // Count of empty
    const auto counts = count_annotations(emptyAnnot);
    MNE_VERIFY(counts.empty());
}

//=============================================================================================================

void TestCoreAnnotationEventUtils::testFirstSampleOffset()
{
    const int firstSample = 1000;
    const double sfreq = 200.0;

    // Events with samples relative to firstSample
    constexpr std::array values{1000, 1200, 0, 0, 1, 2};
    const MatrixView<const int> events(values.data(), 2, 3);

    Annotations annot = annotations_from_events(events, sfreq, std::map<int, std::string>(), firstSample);

    MNE_COMPARE(annot.size(), std::size_t{2});
    MNE_VERIFY(std::abs(annot[0].onset - 0.0) < 1e-9); // (1000 - 1000) / 200 = 0.0
    MNE_VERIFY(std::abs(annot[1].onset - 1.0) < 1e-9); // (1200 - 1000) / 200 = 1.0

    // Convert back with firstSample
    const auto recovered = events_from_annotations(annot, sfreq, std::map<std::string, int, std::less<>>(), firstSample);

    MNE_COMPARE((recovered[0, 0]), 1000);
    MNE_COMPARE((recovered[1, 0]), 1200);

    // MNE-Python 1.13.2 events_from_annotations on an 8 Hz RawArray, first_samp=1000.
    Annotations ties;
    for (const double onset : {0.0625, 0.1875, 0.3125, 0.4375}) {
        ties.append(onset, 0.0, "1");
    }
    const auto rounded = events_from_annotations(ties, 8.0, {}, firstSample);
    constexpr std::array expected{1000, 1002, 1002, 1004};
    MNE_COMPARE(rounded.extent(0), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        MNE_COMPARE((rounded[i, 0]), expected[i]);
    }
    constexpr auto low = std::numeric_limits<int>::min();
    constexpr auto high = std::numeric_limits<int>::max();
    constexpr std::array distant{high, 0, 1};
    const auto far = annotations_from_events(MatrixView<const int>(distant.data(), 1, 3), 8.0, {}, low);
    MNE_COMPARE(far.size(), std::size_t{1});
    MNE_COMPARE(far[0].onset, (static_cast<double>(high) - low) / 8.0);
    const auto restored = events_from_annotations(far, 8.0, {}, low);
    MNE_COMPARE((restored[0, 0]), high);
    MNE_COMPARE(events_from_annotations(ties, 8.0, {}, high).extent(0), std::size_t{0});
    MNE_COMPARE(events_from_annotations(ties, std::numeric_limits<double>::infinity()).extent(0), std::size_t{0});
}

//=============================================================================================================

MNE_TEST_MAIN(TestCoreAnnotationEventUtils, MNE_TEST(testAnnotationsFromEvents), MNE_TEST(testAnnotationsFromEventsWithMap), MNE_TEST(testEventsFromAnnotations), MNE_TEST(testEventsFromAnnotationsWithMap), MNE_TEST(testRoundTrip), MNE_TEST(testRoundTripAnnotations), MNE_TEST(testCountAnnotations), MNE_TEST(testEmptyInputs), MNE_TEST(testFirstSampleOffset))
