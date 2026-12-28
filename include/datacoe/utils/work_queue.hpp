#pragma once

#include <functional>

namespace datacoe
{
    /**
     * Returns when every async call made before it is done.
     *
     * save, load, save_async, load_async, delete_save and wait_for_pending deadlock when called from inside to_json,
     * from_json, the default constructor of a saved struct or a logcoe sink.
     */
    void wait_for_pending();

    namespace internal
    {
        // Work runs one at a time, in order. It runs on the caller when there is no work thread.
        void queue_work(std::function<void()> work);
        // For tests only. The next queue_work() starts the thread again.
        void stop_work_thread();
    } // namespace internal
} // namespace datacoe
