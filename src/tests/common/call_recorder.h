//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     call_recorder.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The idioms of the tests that used QSignalSpy and an event loop: the calls of a callback with their
 *           arguments, and the tasks other threads hand over to the test thread (TASK 26, D60).
 *
 * @code
 * std::vector<mne::test::Call> spy;
 * worker.setFinishedCallback(mne::test::record_into(spy));
 * worker.process();
 * MNE_COMPARE(spy.size(), 1);
 * MNE_VERIFY(spy.at(0).at<bool>(0));
 *
 * mne::test::TaskQueue receiver;
 * SourceEstimateSession session(receiver.dispatcher());
 * MNE_TRY_COMPARE((receiver.process(), loaded.size()), 1);
 * @endcode
 */

#ifndef MNE_TESTS_CALL_RECORDER_H
#define MNE_TESTS_CALL_RECORDER_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <any>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::test
//=============================================================================================================

namespace mne::test
{

//=============================================================================================================
/**
 * The arguments of one call of a callback, as QSignalSpy records those of a signal.
 *
 * @since 3.0.0
 */
class Call
{
public:
    /**
     * Keeps a copy of each argument.
     *
     * @param[in] args   The arguments of the call.
     */
    template<typename... Args>
    explicit Call(const Args&... args)
    : m_args{std::any(args)...}
    {
    }

    /**
     * @param[in] index   The argument, from 0.
     *
     * @return The argument as the type it was passed as; std::bad_any_cast for another type.
     */
    template<typename T>
    [[nodiscard]] T at(std::size_t index) const
    {
        return std::any_cast<T>(m_args.at(index));
    }

    /**
     * @return The number of arguments.
     */
    [[nodiscard]] std::size_t size() const noexcept
    {
        return m_args.size();
    }

private:
    std::vector<std::any> m_args;
};

//=============================================================================================================
/**
 * A callback that appends each of its calls to @p calls, as a QSignalSpy connected to a signal.
 *
 * @param[in, out] calls   The calls; it must outlive the callback.
 *
 * @return The callback, for any argument types.
 *
 * @since 3.0.0
 */
inline auto record_into(std::vector<Call>& calls)
{
    return [&calls](const auto&... args) {
        calls.emplace_back(args...);
    };
}

//=============================================================================================================
/**
 * Removes the first call, as QList::takeFirst().
 *
 * @param[in, out] calls   The calls; not empty.
 *
 * @return The first call.
 *
 * @since 3.0.0
 */
inline Call take_first(std::vector<Call>& calls)
{
    Call first = std::move(calls.front());
    calls.erase(calls.begin());
    return first;
}

//=============================================================================================================
/**
 * The event loop of the test thread: other threads post tasks, the test runs them in order when it processes the
 * queue, as a QObject receives queued calls and the event loop of QTRY_COMPARE runs them.
 *
 * @since 3.0.0
 */
class TaskQueue
{
public:
    TaskQueue() = default;
    TaskQueue(const TaskQueue&) = delete;
    TaskQueue& operator=(const TaskQueue&) = delete;

    /**
     * Hands @p task to the test thread; from any thread.
     *
     * @param[in] task   Runs at the next process().
     */
    void post(std::function<void()> task)
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_tasks.push_back(std::move(task));
    }

    /**
     * @return A dispatcher (std::function<void(std::function<void()>)>) that posts to this queue; the queue must
     *         outlive it.
     */
    [[nodiscard]] std::function<void(std::function<void()>)> dispatcher()
    {
        return [this](std::function<void()> task) {
            post(std::move(task));
        };
    }

    /**
     * Runs the tasks posted so far, in order, on the calling thread.
     */
    void process()
    {
        std::deque<std::function<void()>> tasks;
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            tasks.swap(m_tasks);
        }
        for (std::function<void()>& task : tasks) {
            task();
        }
    }

private:
    std::mutex m_mutex;
    std::deque<std::function<void()>> m_tasks;
};

} // namespace mne::test

#endif // MNE_TESTS_CALL_RECORDER_H
