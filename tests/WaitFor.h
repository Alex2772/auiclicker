#pragma once

#include <AUI/Thread/AAsyncHolder.h>
#include <AUI/Thread/AEventLoop.h>
#include <AUI/Thread/AThread.h>

/**
 * @brief How long waitFor waits unless told otherwise.
 */
constexpr auto DEFAULT_TIMEOUT = std::chrono::seconds(3);

/**
 * @brief Runs the event loop of the main thread until `condition` holds.
 * @details
 * The condition is checked after the messages of the thread and after every slice of time, so a change made by
 * another thread, which the loop is not told of, is noticed as well.
 * @return false if it doesn't hold within `timeout`.
 */
inline bool waitFor(const std::function<bool()>& condition, std::chrono::milliseconds timeout = DEFAULT_TIMEOUT) {
    constexpr auto SLICE = std::chrono::milliseconds(5);
    AEventLoop loop;
    IEventLoop::Handle handle(&loop);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!condition()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        // the holder makes the timer wake the loop up; a future nobody waits for would leave the loop asleep
        AAsyncHolder slice;
        slice << AThread::asyncSleep(SLICE);
        while (!slice.empty()) {
            loop.iteration();
        }
    }
    return true;
}
