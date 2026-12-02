//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_thread_policy.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests for thread pinning, priority and NUMA node CPUs, directly and through a backend's URI.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#if defined(__linux__)
#include <sys/resource.h>
#endif

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest/QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{
#if defined(__APPLE__) || defined(__EMSCRIPTEN__)
constexpr bool kCanPin = false;
#else
constexpr bool kCanPin = true;
#endif
} // namespace

//=============================================================================================================

class TestThreadPolicy : public QObject
{
    Q_OBJECT

private slots:
    void testNumaNodeCpus();
    void testPinThisThread();
    void testPinRejectsBadCpus();
    void testPriority();
    void testPriorityPermissionDenied();
    void testStartThread();
    void testBackendThreadPolicy_data();
    void testBackendThreadPolicy();
};

//=============================================================================================================

void TestThreadPolicy::testNumaNodeCpus()
{
    auto cpus = acqNumaNodeCpus(0);
    QVERIFY(cpus);
    QVERIFY(!cpus->empty());
    QVERIFY(std::is_sorted(cpus->begin(), cpus->end()));
    QVERIFY(std::adjacent_find(cpus->begin(), cpus->end()) == cpus->end());
    QVERIFY(cpus->back() < std::max(1U, std::thread::hardware_concurrency()) + 4096U);
    QVERIFY(acqNumaNodeCpus(-1).error() == StreamErrorCode::InvalidParameter);
    QVERIFY(acqNumaNodeCpus(1 << 20).error() == StreamErrorCode::InvalidParameter);
}

//=============================================================================================================

void TestThreadPolicy::testPinThisThread()
{
    const std::vector<unsigned> all = acqNumaNodeCpus(0).value();
    StreamError pinned;
    StreamError unpinned;
    std::vector<int> seen;
    int target = -1;
    std::thread worker([&] {
        // The CPU the thread runs on is one this process may use, even in a container with a CPU quota.
        target = acqCurrentCpu();
        const unsigned cpu = target >= 0 ? static_cast<unsigned>(target) : all.back();
        pinned = acqPinThisThread(std::span<const unsigned>(&cpu, 1));
        // The scheduler may not move the thread off its only CPU, however often it yields.
        for (int i = 0; i < 1000; ++i) {
            seen.push_back(acqCurrentCpu());
            std::this_thread::yield();
        }
        unpinned = acqPinThisThread(all);
    });
    worker.join();
    if (!kCanPin) {
        QVERIFY(pinned.code() == StreamErrorCode::PlatformUnsupported);
        QVERIFY(std::all_of(seen.begin(), seen.end(), [](int cpu) { return cpu == -1; }));
        return;
    }
    QVERIFY2(pinned.ok(), pinned.text().c_str());
    QVERIFY(unpinned.ok());
    QVERIFY(target >= 0);
    QVERIFY(std::all_of(seen.begin(), seen.end(), [&](int cpu) { return cpu == target; }));
}

//=============================================================================================================

void TestThreadPolicy::testPinRejectsBadCpus()
{
    const StreamErrorCode expected = kCanPin ? StreamErrorCode::InvalidParameter : StreamErrorCode::PlatformUnsupported;
    QVERIFY(acqPinThisThread({}).code() == expected);
    const unsigned missing = 1U << 20;
    QVERIFY(acqPinThisThread(std::span<const unsigned>(&missing, 1)).code() == expected);
    ThreadPolicy policy;
    QVERIFY(acqApplyThreadPolicy(policy).ok()); // no CPUs, normal priority: nothing to change
    policy.cpus = {missing};
    QVERIFY(acqApplyThreadPolicy(policy).code() == expected);
}

//=============================================================================================================

void TestThreadPolicy::testPriority()
{
    using P = ThreadPriority;
    const std::vector<P> sequence = {P::Normal, P::High, P::Normal, P::Realtime, P::Normal, P::Realtime, P::High};
    std::vector<StreamError> results;
    std::thread worker([&] {
        for (const P p : sequence) {
            results.push_back(acqSetThisThreadPriority(p));
        }
    });
    worker.join();
    for (std::size_t i = 0; i < sequence.size(); ++i) {
        const StreamError& e = results[i];
#if defined(__linux__)
        // Unprivileged users may lack CAP_SYS_NICE; that must be reported as such, not as another failure.
        const bool refused = sequence[i] != P::Normal && e.code() == StreamErrorCode::PermissionDenied;
#elif defined(__APPLE__)
        // The time-constraint policy opts a thread out of QoS; afterwards it can return to normal only.
        const bool refused = i == sequence.size() - 1 && e.code() == StreamErrorCode::InvalidState;
#else
        const bool refused = false;
#endif
        QVERIFY2(e.ok() || refused, (std::to_string(i) + ": " + e.text()).c_str());
    }
}

//=============================================================================================================

void TestThreadPolicy::testPriorityPermissionDenied()
{
#if !defined(__linux__)
    QSKIP("RLIMIT_RTPRIO limits realtime priorities on Linux only");
#else
    // Without CAP_SYS_NICE a soft RLIMIT_RTPRIO of 0 refuses SCHED_FIFO; that is PermissionDenied, not DeviceIo.
    rlimit original{};
    QCOMPARE(getrlimit(RLIMIT_RTPRIO, &original), 0);
    rlimit none = original;
    none.rlim_cur = 0;
    QCOMPARE(setrlimit(RLIMIT_RTPRIO, &none), 0);
    StreamError refused;
    std::thread worker([&refused] {
        refused = acqSetThisThreadPriority(ThreadPriority::Realtime);
        static_cast<void>(acqSetThisThreadPriority(ThreadPriority::Normal));
    });
    worker.join();
    QCOMPARE(setrlimit(RLIMIT_RTPRIO, &original), 0);
    if (refused.ok()) {
        QSKIP("this process may raise its priority without a limit (CAP_SYS_NICE)");
    }
    QCOMPARE(refused.code(), StreamErrorCode::PermissionDenied);
    QVERIFY(refused.context().starts_with("SCHED_FIFO: "));
    QVERIFY(refused.text().starts_with(acqErrorInfo(StreamErrorCode::PermissionDenied).message));
#endif
}

//=============================================================================================================

void TestThreadPolicy::testStartThread()
{
    std::atomic<int> runs{0};
    auto thread = start_thread({}, [&runs] { ++runs; });
    QVERIFY(thread);
    thread->join();
    QCOMPARE(runs.load(), 1);

    // A refused policy runs nothing and leaves no thread behind
    ThreadPolicy refused;
    refused.cpus = {1U << 20};
    auto none = start_thread(refused, [&runs] { ++runs; });
    QVERIFY(!none);
    QCOMPARE(none.error().code(), kCanPin ? StreamErrorCode::InvalidParameter : StreamErrorCode::PlatformUnsupported);
    QCOMPARE(runs.load(), 1);
}

//=============================================================================================================

void TestThreadPolicy::testBackendThreadPolicy_data()
{
    QTest::addColumn<QString>("params");
    QTest::addColumn<int>("openError");
    QTest::addColumn<int>("startError");
    const int none = int(StreamErrorCode::None);
    const int bad = int(StreamErrorCode::InvalidParameter);
    QTest::newRow("default") << "" << none << none;
    QTest::newRow("normal priority") << "&priority=normal" << none << none;
    QTest::newRow("unknown priority") << "&priority=turbo" << bad << none;
    QTest::newRow("cpu list") << "&cpus=0" << none << (kCanPin ? none : int(StreamErrorCode::PlatformUnsupported));
    QTest::newRow("not a number") << "&cpus=0,x" << bad << none;
    QTest::newRow("empty list") << "&cpus=" << bad << none;
    QTest::newRow("no such cpu") << "&cpus=1048576" << none << (kCanPin ? bad : int(StreamErrorCode::PlatformUnsupported));
}

void TestThreadPolicy::testBackendThreadPolicy()
{
    QFETCH(QString, params);
    QFETCH(int, openError);
    QFETCH(int, startError);
    auto device = AcquisitionDevice::open("synthetic://?eeg=2&realtime=0&duration=1" + params.toStdString());
    QCOMPARE(int(device ? StreamErrorCode::None : device.error().code()), openError);
    if (!device) {
        return;
    }
    auto reader = device->stream().reader(StreamReader::ReadMode::Lossless);
    const StreamError started = device->start();
    QCOMPARE(int(started.code()), startError);
    if (!started.ok()) {
        QCOMPARE(device->state(), DeviceState::Opened); // a refused policy starts nothing
        return;
    }
    std::uint64_t samples = 0;
    while (auto view = reader->lease(1, 5s)) {
        samples += (*view)->sampleCount();
    }
    QCOMPARE(samples, std::uint64_t(1000));
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestThreadPolicy)
#include "test_acq_thread_policy.moc"
