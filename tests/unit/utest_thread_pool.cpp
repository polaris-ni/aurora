/// 测试类型: unit
/// 目标单元: include/aurora/core/thread_pool.h
/// 测试说明: 线程池的默认 worker 数下限、构造线程数与零回退、submit 经 future 返回值/传播异常、void 任务与 execute
/// 完成通知、execute 吞异常保 worker 存活、pending_count 排队观测、default_pool 进程级单例（全部用 future +
/// 充裕超时等待，不做时序假设）；deferred 延迟排空模式（force_deferred，Emscripten 无 pthreads 的编译期形态）：
/// 入队不执行、pump 帧尾排空、预算不含重入队任务、异常吞掉、析构排空、非 deferred 池 pump 恒 0；
/// deferred 构建另证宿主泵接线：`Application::step_frame()` 帧尾在**空闲帧**（无 present）也排空 default_pool

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#include "aurora/app/application.h"
#include "aurora/core/thread_pool.h"
#include "aurora/widget/text.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_thread_pool {

AURORA_TEST_CASE(default_worker_count_at_least_two) {
    // hardware_concurrency 查询失败/单核时下限为 2。
    AURORA_TEST_CHECK_GE(aurora::ThreadPool::default_worker_count(), std::size_t{2});
}

AURORA_TEST_CASE(deferred_pool_queues_until_pump) {
    // deferred：任务只入队，pump() 在当前线程执行；不启动任何 worker。
    aurora::ThreadPool pool{4, /*force_deferred=*/true};
    AURORA_TEST_CHECK_TRUE(pool.is_deferred());
    AURORA_TEST_CHECK_EQ(pool.worker_count(), std::size_t{0});

    int ran = 0;
    pool.execute([&ran]() -> void { ++ran; });
    AURORA_TEST_CHECK_EQ(ran, 0);
    AURORA_TEST_CHECK_EQ(pool.pending_count(), std::size_t{1});

    AURORA_TEST_CHECK_EQ(pool.pump(), std::size_t{1});
    AURORA_TEST_CHECK_EQ(ran, 1);
    AURORA_TEST_CHECK_EQ(pool.pending_count(), std::size_t{0});
    AURORA_TEST_CHECK_EQ(pool.pump(), std::size_t{0});  // 空队列：无事可做
}

AURORA_TEST_CASE(deferred_submit_resolves_via_pump) {
    aurora::ThreadPool pool{2, /*force_deferred=*/true};
    auto fut = pool.submit([]() -> int { return 21 * 2; });
    AURORA_TEST_CHECK_EQ(pool.pending_count(), std::size_t{1});
    AURORA_TEST_CHECK_EQ(pool.pump(), std::size_t{1});
    AURORA_TEST_CHECK_EQ(fut.wait_for(std::chrono::seconds{5}), std::future_status::ready);
    AURORA_TEST_CHECK_EQ(fut.get(), 42);

    // 异常经 promise 走同一通道：pump 后由 future 携带。
    auto bad = pool.submit([]() -> int { throw std::runtime_error{"deferred fail"}; });
    AURORA_TEST_CHECK_EQ(pool.pump(), std::size_t{1});
    bool threw = false;
    try {
        (void)bad.get();
    } catch (const std::runtime_error &e) {
        threw = true;
        AURORA_TEST_CHECK_STREQ(e.what(), "deferred fail");
    }
    AURORA_TEST_CHECK_TRUE(threw);
}

AURORA_TEST_CASE(deferred_pump_budget_excludes_requeued_jobs) {
    // 契约：pump 只执行「进入时已入队」的任务——自我续命任务留待下一次，饿不死宿主帧。
    aurora::ThreadPool pool{2, /*force_deferred=*/true};
    int generations = 0;
    pool.execute([&pool, &generations]() -> void {
        ++generations;
        pool.execute([&pool, &generations]() -> void {  // 帧内向本池再投一单
            ++generations;
            (void)pool;
        });
    });
    AURORA_TEST_CHECK_EQ(pool.pump(), std::size_t{1});  // 本轮只跑第 1 代
    AURORA_TEST_CHECK_EQ(generations, 1);
    AURORA_TEST_CHECK_EQ(pool.pending_count(), std::size_t{1});
    AURORA_TEST_CHECK_EQ(pool.pump(), std::size_t{1});  // 第 2 代在下一轮
    AURORA_TEST_CHECK_EQ(generations, 2);
}

AURORA_TEST_CASE(deferred_execute_swallows_exceptions) {
    // 与 worker 模式的 execute 契约一致：异常在任务包裹层吞掉，后续任务照常排空。
    aurora::ThreadPool pool{2, /*force_deferred=*/true};
    int after = 0;
    pool.execute([]() -> void { throw std::runtime_error{"boom"}; });
    pool.execute([&after]() -> void { ++after; });
    AURORA_TEST_CHECK_EQ(pool.pump(), std::size_t{2});
    AURORA_TEST_CHECK_EQ(after, 1);
}

AURORA_TEST_CASE(deferred_destructor_drains_pending_queue) {
    // 析构语义对齐 worker 池（stop 前排空）：未 pump 的任务在析构时执行，不静默丢弃。
    int ran = 0;
    {
        aurora::ThreadPool pool{2, /*force_deferred=*/true};
        pool.execute([&ran]() -> void { ++ran; });
        AURORA_TEST_CHECK_EQ(ran, 0);
    }
    AURORA_TEST_CHECK_EQ(ran, 1);
}

AURORA_TEST_CASE(worker_pool_pump_is_noop) {
    AURORA_TEST_REQUIRE_THREADS();
    // 非 deferred 池 pump() 恒 0——排空归 worker 线程，宿主无参与；等任务完成再离开作用域。
    aurora::ThreadPool pool{2};
    AURORA_TEST_REQUIRE_TRUE(!pool.is_deferred());
    auto ran = std::make_shared<std::atomic<int>>(0);
    auto done = std::make_shared<std::promise<void>>();
    auto fut = done->get_future();
    pool.execute([ran, done]() -> void {
        ran->fetch_add(1);
        done->set_value();
    });
    AURORA_TEST_CHECK_EQ(pool.pump(), std::size_t{0});
    AURORA_TEST_CHECK_EQ(fut.wait_for(std::chrono::seconds{5}), std::future_status::ready);
    AURORA_TEST_CHECK_EQ(ran->load(), 1);
}

AURORA_TEST_CASE(constructor_scales_workers_and_rejects_zero) {
    AURORA_TEST_REQUIRE_THREADS();
    const aurora::ThreadPool pool{3};
    AURORA_TEST_CHECK_EQ(pool.worker_count(), std::size_t{3});

    // 0 视为非法 worker 数：回退到 default_worker_count()。
    const aurora::ThreadPool fallback{0};
    AURORA_TEST_CHECK_EQ(fallback.worker_count(), aurora::ThreadPool::default_worker_count());
}

AURORA_TEST_CASE(submit_returns_value_via_future) {
    AURORA_TEST_REQUIRE_THREADS();
    aurora::ThreadPool pool{2};
    auto fut = pool.submit([]() -> int { return 21 * 2; });
    AURORA_TEST_CHECK_EQ(fut.wait_for(std::chrono::seconds{5}), std::future_status::ready);
    AURORA_TEST_CHECK_EQ(fut.get(), 42);
}

AURORA_TEST_CASE(submit_propagates_exceptions_through_future) {
    AURORA_TEST_REQUIRE_THREADS();
    aurora::ThreadPool pool{2};
    auto fut = pool.submit([]() -> int { throw std::runtime_error{"task failed"}; });
    AURORA_TEST_CHECK_EQ(fut.wait_for(std::chrono::seconds{5}), std::future_status::ready);
    bool threw = false;
    try {
        (void)fut.get();
    } catch (const std::runtime_error &e) {
        threw = true;
        AURORA_TEST_CHECK_STREQ(e.what(), "task failed");
    }
    AURORA_TEST_CHECK_TRUE(threw);
}

AURORA_TEST_CASE(void_submit_and_execute_complete_deterministically) {
    AURORA_TEST_REQUIRE_THREADS();
    aurora::ThreadPool pool{2};

    // submit 的 void 形态：future 就绪即任务已完成。
    bool ran = false;
    const auto fut = pool.submit([&ran]() -> void { ran = true; });
    AURORA_TEST_CHECK_EQ(fut.wait_for(std::chrono::seconds{5}), std::future_status::ready);
    AURORA_TEST_CHECK_TRUE(ran);

    // execute 为 fire-and-forget：经 promise 观测完成。
    std::promise<void> done;
    const auto done_fut = done.get_future();
    pool.execute([&done]() -> void { done.set_value(); });
    AURORA_TEST_CHECK_EQ(done_fut.wait_for(std::chrono::seconds{5}), std::future_status::ready);
}

AURORA_TEST_CASE(execute_swallows_exceptions_fire_and_forget) {
    AURORA_TEST_REQUIRE_THREADS();
    // 契约：execute 任务的异常在 worker 内吞掉，绝不跨出 worker 线程。
    aurora::ThreadPool pool{1};  // 单 worker 保证 FIFO 顺序
    std::promise<int> survived;
    auto fut = survived.get_future();
    pool.execute([]() -> void { throw std::runtime_error{"fire and forget"}; });
    pool.execute([&survived]() -> void { survived.set_value(1); });
    AURORA_TEST_CHECK_EQ(fut.wait_for(std::chrono::seconds{5}), std::future_status::ready);
    AURORA_TEST_CHECK_EQ(fut.get(), 1);  // 后续任务仍被消费：worker 未被异常杀死
}

AURORA_TEST_CASE(pending_count_reflects_queued_work) {
    AURORA_TEST_REQUIRE_THREADS();
    aurora::ThreadPool pool{1};
    std::promise<void> release;
    const auto gate = release.get_future().share();  // 多个任务共享等待同一闸门
    std::vector<std::future<void>> running;
    running.reserve(4);
    for (int i = 0; i < 4; ++i) {
        running.push_back(pool.submit([gate]() -> void { gate.wait(); }));
    }
    // 截止时间轮询（最多 5s、每 10ms 一次）：单 worker 执行 1 个，其余 3 个排队。
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    while (std::chrono::steady_clock::now() < deadline && pool.pending_count() < 3) {
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    AURORA_TEST_CHECK_GE(pool.pending_count(), std::size_t{3});

    // 放闸后全部任务完成，队列清空。
    release.set_value();
    for (auto &f : running) {
        AURORA_TEST_CHECK_EQ(f.wait_for(std::chrono::seconds{5}), std::future_status::ready);
    }
    AURORA_TEST_CHECK_EQ(pool.pending_count(), std::size_t{0});
}

AURORA_TEST_CASE(default_pool_is_process_wide_singleton) {
    AURORA_TEST_REQUIRE_THREADS();
    // Meyers 单例：跨调用同址。
    AURORA_TEST_CHECK(&aurora::ThreadPool::default_pool() == &aurora::ThreadPool::default_pool());
    auto fut = aurora::ThreadPool::default_pool().submit([]() -> int { return 40 + 2; });
    AURORA_TEST_CHECK_EQ(fut.wait_for(std::chrono::seconds{5}), std::future_status::ready);
    AURORA_TEST_CHECK_EQ(fut.get(), 42);
}

AURORA_TEST_CASE(frame_loop_drains_deferred_default_pool) {
#if AURORA_CAP_THREADS == 0
    // 无 pthreads 构建（浏览器 / 裸 Node）的宿主排空点回归位：`Application::step_frame()`
    // 帧尾（步骤 7）泵 default_pool。刻意用静态场景——首帧后无脏区即整段跳过 present，
    // 若排空点仍挂在上屏路径（旧接线）则任务在此饿死，本例即红。
    aurora::WindowOptions o;
    o.title = "drain";
    o.size = aurora::Size{.width = 120.0F, .height = 80.0F};
    o.max_frames = 3;
    o.power_saving = false;  // 无 OS 等待通道：忙轮询，帧数确定
    aurora::HeadlessOptions h;
    static_cast<aurora::WindowOptions &>(h) = o;
    auto window = aurora::create_window(h);
    AURORA_TEST_REQUIRE_TRUE(static_cast<bool>(window));

    std::atomic<std::size_t> ran{0};
    aurora::Application app{aurora::Scene{aurora::Node{std::make_shared<aurora::Text>("idle")}},
                            std::move(window.value()), o};
    aurora::ThreadPool::default_pool().execute([&ran]() -> void { ran.fetch_add(1, std::memory_order_release); });
    app.run();

    AURORA_TEST_CHECK_GE(ran.load(std::memory_order_acquire), std::size_t{1});
#else
    AURORA_TEST_SKIP(
        "the deferred host pump only holds when pthreads are absent and the Headless backend is in place "
        "(native builds own worker threads and need no end-of-frame pump)");
#endif
}

AURORA_TEST_CASE(interruptible_wait_for_waits_full_duration_while_running) {
    AURORA_TEST_REQUIRE_THREADS();
    // 非 deferred 池：interruptible_wait_for 在 stop_ 为 false 时语义等同 sleep_for，
    // 等待时长 ≈ 给定窗口。不早醒（20ms 内未置位）是核心语义；完成等待用带截止的轮询
    // 容忍 CI 加载机的 worker 线程启动调度抖动（避免固定窗口误判）。
    aurora::ThreadPool pool{2};
    AURORA_TEST_CHECK_FALSE(pool.is_deferred());
    std::atomic<bool> done{false};
    const auto armed = std::chrono::steady_clock::now();  // 早于入队：worker 起点必不早于此刻
    pool.execute([&pool, &done]() -> void {
        pool.interruptible_wait_for(std::chrono::milliseconds{80});
        done.store(true, std::memory_order_release);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
    // sleep_for 只保下限：加载机上 20ms 可能睡超 80ms 等待窗口，worker 此时已合法完成
    // ⇒ 按实测墙钟决定「不早醒」判据是否适用（睡超窗口时判据失效，交由下方完成轮询兜底）。
    const auto probed = std::chrono::steady_clock::now();
    if (probed - armed < std::chrono::milliseconds{80}) {
        AURORA_TEST_CHECK_FALSE(done.load(std::memory_order_acquire));  // 不早醒（< 80ms 窗口）
    }
    bool completed = false;
    for (int i = 0; i < 200; ++i) {  // 200 × 10ms = 2s 充裕截止
        if (done.load(std::memory_order_acquire)) {
            completed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    AURORA_TEST_CHECK_TRUE(completed);
}

AURORA_TEST_CASE(interruptible_wait_for_wakes_early_when_pool_destroyed) {
    AURORA_TEST_REQUIRE_THREADS();
    // 关键回归：进程退出时 default_pool 析构置 stop_ + notify_all；
    // 等待中的 interruptible_wait_for 应被立即唤醒，而非睡满整个超时窗口。
    // 用局部非 deferred 池复现同一析构路径（进程级单例不可在用例内析构）。
    auto pool = std::make_shared<aurora::ThreadPool>(2);
    AURORA_TEST_CHECK_FALSE(pool->is_deferred());
    std::atomic<bool> woke{false};
    pool->execute([&pool, &woke]() -> void {
        pool->interruptible_wait_for(std::chrono::seconds{30});  // 若不被唤醒会睡 30s
        woke.store(true, std::memory_order_release);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds{50});  // 让 worker 进入等待
    const auto start = std::chrono::steady_clock::now();
    pool.reset();  // 析构：stop_=true + notify_all → 唤醒等待中的任务 → join 不卡
    const auto elapsed = std::chrono::steady_clock::now() - start;
    AURORA_TEST_CHECK_TRUE(woke.load(std::memory_order_acquire));
    AURORA_TEST_CHECK_LE(elapsed, std::chrono::seconds{2});  // 远小于 30s
}

}  // namespace aurora::test_cases::utest_thread_pool
