#include <datacoe/utils/fail_point.hpp>
#include <datacoe/utils/task_thread.hpp>
#include <datacoe/utils/work_queue.hpp>
#include <datacoe_config.hpp>
#include <cstdlib>
#include <exception>
#include <format>
#include <mutex>
#include <utility>

#if DATACOE_LOGGING
    #include <logcoe.hpp>
#endif

namespace datacoe
{
    namespace internal
    {
        namespace
        {
            struct work_state
            {
                task_thread thread;
                std::mutex start_mutex; // guards the flags, and keeps start() from running once the exit began
                bool exiting = false;
                bool exit_handler_set = false;
            };

            work_state &state()
            {
                // Never destroyed, because a static destructor in the game may still save after ours would have run.
                static work_state &s_state = *new work_state;
                return s_state;
            }

#if !defined(__EMSCRIPTEN__)
            void finish_at_exit()
            {
                {
                    std::scoped_lock lock(state().start_mutex);
                    state().exiting = true;
                }
                // Outside the lock, so queue_work() on another thread doesn't wait for all the queued saves.
                state().thread.stop();
            }

            void start_work_thread()
            {
                std::scoped_lock lock(state().start_mutex);
                if (state().exiting) return;

                try
                {
                    throw_if_failing(fail_point::thread_start);
                    state().thread.start();
                }
                catch (const std::exception &e)
                {
                    logcoe::warning(
                        std::format("datacoe: could not start the work thread, working on the caller: {}", e.what()));
                    return;
                }

                if (!state().exit_handler_set)
                {
                    std::atexit(finish_at_exit);
                    state().exit_handler_set = true;
                }
            }
#endif
        } // namespace

        void queue_work(std::function<void()> work)
        {
#if !defined(__EMSCRIPTEN__)
            // On every call, so a start that failed once gets another try. Does nothing while the thread runs.
            start_work_thread();
#endif
            state().thread.post(std::move(work));
            state().thread.run_pending();
        }

        void stop_work_thread()
        {
            state().thread.stop();
        }
    } // namespace internal

    void wait_for_pending()
    {
        internal::state().thread.run_and_wait([]() { });
    }
} // namespace datacoe
