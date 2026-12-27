#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace datacoe
{
    namespace internal
    {
        /**
         * Runs posted tasks in order. Any thread may post. start() and stop() must not run at the same time as each
         * other, and a task must not call run_and_wait(), run_pending() or stop().
         */
        class task_thread
        {
            std::vector<std::function<void()>> m_tasks;
            std::thread m_thread;
            std::condition_variable m_wake;
            std::condition_variable m_task_done;
            std::mutex m_queue_mutex; // guards m_tasks, m_running and m_stopping
            std::mutex m_run_mutex;   // held while tasks run, taken before m_queue_mutex
            bool m_running = false;
            bool m_stopping = false;

            void run_once(bool on_task_thread);
            void thread_loop();
            [[nodiscard]] bool has_tasks();

        public:
            task_thread() = default;
            ~task_thread();

            task_thread(const task_thread &) = delete;
            task_thread &operator=(const task_thread &) = delete;

            // Without it, tasks run on the caller in run_pending().
            void start();
            void post(std::function<void()> task);
            void run_and_wait(std::function<void()> task);
            // Does nothing while the thread runs.
            void run_pending();
            // Finishes the queued tasks, then joins. Later tasks stay queued for the next start() or run_pending().
            void stop();
        };
    } // namespace internal
} // namespace datacoe
