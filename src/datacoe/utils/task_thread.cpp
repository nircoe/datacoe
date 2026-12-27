#include <datacoe/utils/task_thread.hpp>
#include <utility>

namespace datacoe
{
    namespace internal
    {
        void task_thread::run_once(bool on_task_thread)
        {
            std::scoped_lock run_lock(m_run_mutex);

            // Tasks run with the queue unlocked, so a slow one never blocks a thread that posts.
            std::vector<std::function<void()>> tasks;
            {
                std::scoped_lock queue_lock(m_queue_mutex);
                // start() may have run while this caller waited for the run mutex
                if (m_running && !on_task_thread) return;
                tasks.swap(m_tasks);
            }

            for (auto &task : tasks)
            {
                task();
                task = nullptr; // a task can hold a lot of memory, don't keep it until the batch ends
            }
        }

        void task_thread::thread_loop()
        {
            while (true)
            {
                run_once(true);

                std::unique_lock lock(m_queue_mutex);
                m_wake.wait(lock, [this]() { return m_stopping || !m_tasks.empty(); });

                if (m_stopping && m_tasks.empty()) return;
            }
        }

        bool task_thread::has_tasks()
        {
            std::scoped_lock lock(m_queue_mutex);

            return !m_tasks.empty();
        }

        task_thread::~task_thread()
        {
            stop();
        }

        void task_thread::start()
        {
            std::scoped_lock lock(m_queue_mutex);
            if (m_running) return;

            m_stopping = false;
            m_thread = std::thread([this]() { thread_loop(); });
            m_running = true; // last, because std::thread throws when the system has no thread to give
        }

        void task_thread::post(std::function<void()> task)
        {
            {
                std::scoped_lock lock(m_queue_mutex);
                m_tasks.push_back(std::move(task));
            }
            m_wake.notify_one();
        }

        void task_thread::run_and_wait(std::function<void()> task)
        {
            bool done = false;
            post(
                [this, &task, &done]()
                {
                    task();

                    // Notified under the lock, because done is gone as soon as the waiting caller returns.
                    std::scoped_lock lock(m_queue_mutex);
                    done = true;
                    m_task_done.notify_all();
                });
            run_pending();

            std::unique_lock lock(m_queue_mutex);
            m_task_done.wait(lock, [&done]() { return done; });
        }

        void task_thread::run_pending()
        {
            {
                std::scoped_lock lock(m_queue_mutex);
                if (m_running) return;
            }
            run_once(false);
        }

        void task_thread::stop()
        {
            {
                std::scoped_lock lock(m_queue_mutex);
                m_stopping = true;
            }
            m_wake.notify_one();
            if (m_thread.joinable()) m_thread.join();

            {
                std::scoped_lock lock(m_queue_mutex);
                m_running = false;
            }

            // Picks up a task posted between the thread's last look at the queue and the join. Runs at least once, to
            // wait for a batch another caller has taken off the queue and is still running.
            do
            {
                run_once(false);
            } while (has_tasks());
        }
    } // namespace internal
} // namespace datacoe
