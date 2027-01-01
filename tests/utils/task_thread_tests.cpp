#include <datacoe/utils/task_thread.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <thread>
#include <vector>

using namespace datacoe::internal;

//==============================================================================
//              TaskThreadTests - task queue
//==============================================================================

TESTCOE_DESCRIBE_SUITE(TaskThreadTests, "Internal task thread tests");

class TaskThreadTests : public ::testing::Test
{
};

#ifndef __EMSCRIPTEN__
//==============================================================================
//                                    Tasks
//==============================================================================

TEST_F(TaskThreadTests, Tasks)
{
    // Test 1: tasks run in the order they were posted, on another thread
    {
        std::vector<int> order;
        std::thread::id task_thread_id;
        task_thread tasks;
        tasks.start();

        for (int i = 0; i < 100; ++i)
            tasks.post([&order, i]() { order.push_back(i); });
        tasks.run_and_wait([&]() { task_thread_id = std::this_thread::get_id(); });

        ASSERT_EQ(order.size(), 100);
        for (int i = 0; i < 100; ++i)
            EXPECT_EQ(order[i], i);
        EXPECT_NE(task_thread_id, std::this_thread::get_id());
    }

    // Test 2: posts from several threads all run, and each thread's own order is kept
    {
        constexpr int THREADS = 4;
        constexpr int POSTS = 200;
        std::vector<std::vector<int>> orders(THREADS);
        task_thread tasks;
        tasks.start();

        std::vector<std::thread> posters;
        for (int t = 0; t < THREADS; ++t)
            posters.emplace_back(
                [&, t]()
                {
                    for (int i = 0; i < POSTS; ++i)
                        tasks.post([&orders, t, i]() { orders[t].push_back(i); });
                });
        for (auto &poster : posters)
            poster.join();
        tasks.stop();

        for (const auto &order : orders)
        {
            ASSERT_EQ(order.size(), POSTS);
            for (int i = 0; i < POSTS; ++i)
                EXPECT_EQ(order[i], i);
        }
    }

    // Test 3: run_and_wait returns only after its task ran, from several threads
    {
        std::atomic<int> failed = 0;
        task_thread tasks;
        tasks.start();

        std::vector<std::thread> callers;
        for (int t = 0; t < 4; ++t)
            callers.emplace_back(
                [&]()
                {
                    for (int i = 0; i < 50; ++i)
                    {
                        bool ran = false;
                        tasks.run_and_wait([&ran]() { ran = true; });
                        if (!ran) ++failed;
                    }
                });
        for (auto &caller : callers)
            caller.join();

        EXPECT_EQ(failed, 0);
    }

    // Test 4: a task's data is freed right after it runs, before the next task
    {
        auto data = std::make_shared<int>(1);
        std::weak_ptr<int> watcher = data;
        bool freed = false;
        task_thread tasks;

        tasks.post([data]() { });
        tasks.post([&]() { freed = watcher.expired(); });
        data.reset();
        tasks.run_pending();

        EXPECT_TRUE(freed);
    }
}

//==============================================================================
//                                     Stop
//==============================================================================

TEST_F(TaskThreadTests, Stop)
{
    // Test 1: stop finishes the queued tasks, with a thread and without one
    for (bool threaded : {true, false})
    {
        SCOPED_TRACE(threaded);
        int ran = 0;
        task_thread tasks;
        if (threaded) tasks.start();

        tasks.post([]() { std::this_thread::sleep_for(std::chrono::milliseconds(20)); });
        for (int i = 0; i < 10; ++i)
            tasks.post([&ran]() { ++ran; });
        tasks.stop();

        EXPECT_EQ(ran, 10);
    }

    // Test 2: a task posted after stop runs on the next start
    {
        std::atomic<int> ran = 0;
        task_thread tasks;
        tasks.start();
        tasks.start(); // already running, does nothing
        tasks.stop();

        tasks.post([&ran]() { ++ran; });
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        EXPECT_EQ(ran, 0);

        tasks.start();
        std::thread::id id;
        tasks.run_and_wait([&id]() { id = std::this_thread::get_id(); });

        EXPECT_EQ(ran, 1);
        EXPECT_NE(id, std::this_thread::get_id());
        tasks.stop();
        tasks.stop();
    }

    // Test 3: the destructor finishes the queued tasks
    {
        int ran = 0;
        {
            task_thread tasks;
            tasks.start();
            tasks.post([&ran]() { ++ran; });
        }
        EXPECT_EQ(ran, 1);
    }

    // Test 4: stop waits for a batch that another caller is still running
    {
        std::atomic<bool> started = false;
        std::atomic<bool> release = false;
        std::atomic<bool> finished = false;
        task_thread tasks;

        std::thread runner(
            [&]()
            {
                tasks.post(
                    [&]()
                    {
                        started = true;
                        while (!release)
                            std::this_thread::yield();
                        finished = true;
                    });
                tasks.run_pending();
            });
        while (!started)
            std::this_thread::yield();
        std::thread releaser(
            [&]()
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                release = true;
            });

        tasks.stop();
        EXPECT_TRUE(finished);

        releaser.join();
        runner.join();
    }
}
#endif

//==============================================================================
//                               Without A Thread
//==============================================================================

TEST_F(TaskThreadTests, Inline)
{
    // Test 1: tasks run on the caller, and only in run_pending
    {
        std::thread::id task_id;
        task_thread tasks;

        tasks.post([&]() { task_id = std::this_thread::get_id(); });
        EXPECT_EQ(task_id, std::thread::id());

        tasks.run_pending();
        EXPECT_EQ(task_id, std::this_thread::get_id());
    }

    // Test 2: run_and_wait runs its task and the ones before it
    {
        std::vector<int> order;
        task_thread tasks;

        tasks.post([&order]() { order.push_back(1); });
        tasks.run_and_wait([&order]() { order.push_back(2); });

        EXPECT_EQ(order, (std::vector<int>{1, 2}));
    }

#ifndef __EMSCRIPTEN__
    // Test 3: run_pending does nothing while the thread runs
    {
        std::atomic<bool> on_caller = false;
        auto caller = std::this_thread::get_id();
        task_thread tasks;
        tasks.start();

        for (int i = 0; i < 100; ++i)
        {
            tasks.post(
                [&]()
                {
                    if (std::this_thread::get_id() == caller) on_caller = true;
                });
            tasks.run_pending();
        }
        tasks.stop();

        EXPECT_FALSE(on_caller);
    }

    // Test 4: run_pending from several threads never runs two tasks at once or out of order
    {
        constexpr int THREADS = 4;
        constexpr int POSTS = 200;
        std::vector<std::vector<int>> orders(THREADS);
        std::size_t total = 0; // not atomic, so overlapping tasks show up under ThreadSanitizer
        task_thread tasks;

        std::vector<std::thread> callers;
        for (int t = 0; t < THREADS; ++t)
            callers.emplace_back(
                [&, t]()
                {
                    for (int i = 0; i < POSTS; ++i)
                    {
                        tasks.post(
                            [&, t, i]()
                            {
                                ++total;
                                orders[t].push_back(i);
                            });
                        tasks.run_pending();
                    }
                });
        for (auto &caller : callers)
            caller.join();

        EXPECT_EQ(total, THREADS * POSTS);
        for (const auto &order : orders)
        {
            ASSERT_EQ(order.size(), POSTS);
            for (int i = 0; i < POSTS; ++i)
                EXPECT_EQ(order[i], i);
        }
    }

    // Test 5: a caller that waits in run_pending while the thread starts leaves later tasks to the thread
    {
        for (int i = 0; i < 50; ++i)
        {
            SCOPED_TRACE(i);
            std::atomic<bool> slow_started = false;
            std::atomic<bool> release = false;
            std::atomic<bool> waiter_started = false;
            std::thread::id task_id;
            std::thread::id runner_id;
            std::thread::id waiter_id;
            task_thread tasks;

            std::thread runner(
                [&]()
                {
                    runner_id = std::this_thread::get_id();
                    tasks.post(
                        [&]()
                        {
                            slow_started = true;
                            while (!release)
                                std::this_thread::yield();
                        });
                    tasks.run_pending();
                });
            while (!slow_started)
                std::this_thread::yield();
            std::thread waiter(
                [&]()
                {
                    waiter_id = std::this_thread::get_id();
                    waiter_started = true;
                    tasks.run_pending();
                });
            while (!waiter_started)
                std::this_thread::yield();
            // Nothing shows that the waiter reached the run mutex, so give it time. Too little only weakens the test.
            std::this_thread::sleep_for(std::chrono::milliseconds(1));

            tasks.start();
            tasks.post([&]() { task_id = std::this_thread::get_id(); });
            release = true;
            runner.join();
            waiter.join();
            tasks.stop();

            EXPECT_NE(task_id, std::thread::id());
            EXPECT_NE(task_id, runner_id);
            EXPECT_NE(task_id, waiter_id);
        }
    }
#endif
}
