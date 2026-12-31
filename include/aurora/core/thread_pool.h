#pragma once

#include <condition_variable>
#include <future>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

#include "aurora/core/platform.h"  // AURORA_PLATFORM_WASM（禁裸平台宏，见 06-app-platform/12-requirements.md §12.1）

namespace aurora {

/// @brief 有界 worker 线程池（需求 SPEC.FEAT.CORE.ASYNC-CONCURRENCY.001 / specification/01-core.md §6.1
/// 异步层基础设施）。
///
/// 取代「每次 `std::thread().detach()` 直接起 OS 线程」的旧实现：所有后台工作提交到
/// 任务队列，固定数量 worker 线程复用消费。线程数有界（`default_worker_count()`，
/// 默认 `hardware_concurrency()`，下限 2），避免突发 `async` 调用的线程爆炸；
/// 析构时 `stop()` + `join()` 全部 worker，**无 detached 悬挂线程**，进程退出安全。
///
/// **Emscripten 无 pthreads 构建 = 延迟排空（deferred）模式**：浏览器默认单线程，
/// `std::thread` 不可用。此时不启动任何 worker，任务只入队；由宿主在安全点调用
/// `pump()` 在**当前线程**（即主线程）排空——`Application::step_frame()` 已在帧尾接好这一拍
/// （步骤 7，见 `app/application.h`），故 `au::async` / 协程续体在浏览器下随帧回写，不开线程
/// 也不丢任务。排空点刻意**不放在上屏路径**：空闲帧被脏区决策整段跳过就没有 `present()`，
/// 续体会被饿死。以 `-pthread`（`__EMSCRIPTEN_PTHREADS__`，构建开关
/// `AURORA_ENABLE_WASM_PTHREADS`）构建时回到普通 worker 池语义。
/// `force_deferred=true` 可在任意平台显式开延迟模式（供测试与单线程宿主复用）。
/// 注意：deferred 下 `submit()` 的 `future.get()` 不可与 `pump()` 同线程互等（会自锁），
/// 消费续体请用 `Task::then` / 协程或帧尾泵。
///
/// 用法：
/// @code
/// au::ThreadPool::default_pool().execute([] { background_work(); });
/// auto fut = au::ThreadPool::default_pool().submit([] { return compute(); });
/// // fut.get() 取结果（异常经 future 传播）
/// @endcode
///
/// 线程安全：所有公开方法可并发调用（deferred 模式下 `pump()` 只应被单一宿主线程调用）。
class ThreadPool {
  public:
    /// @brief 编译期默认是否 deferred：仅「无 `std::thread` 能力」的构建为 true
    ///        （现状即 Emscripten 未开 `-pthread`，见 platform.h `AURORA_CAP_THREADS`）。
    static constexpr bool AURORA_COMPILE_TIME_DEFERRED = AURORA_CAP_THREADS == 0;

    /// @brief 默认 worker 数：`hardware_concurrency()`，下限 2（单核/查询失败时为 2）。
    /// @return hardware_concurrency() 的原始值（不小于 2 时）；否则回退为 2。
    [[nodiscard]] static auto default_worker_count() -> std::size_t {
        const unsigned hc = std::thread::hardware_concurrency();
        if (hc < 2U) {
            return 2U;
        }
        return hc;
    }

    /// @brief 构造：默认启动 `worker_count` 个 worker 线程；
    /// deferred 模式（`AURORA_COMPILE_TIME_DEFERRED` 或显式 `force_deferred`）不启动线程。
    /// @param worker_count 期望的 worker 线程数（0 回退 `default_worker_count()`）。
    /// @param force_deferred 任意平台强制延迟模式（任务只入队，宿主 pump 排空）。
    explicit ThreadPool(std::size_t worker_count = default_worker_count(), bool force_deferred = false)
        : deferred_(AURORA_COMPILE_TIME_DEFERRED || force_deferred) {
        if (deferred_) {
            return;
        }
        if (worker_count == 0) {
            worker_count = default_worker_count();
        }
        workers_.reserve(worker_count);  // 预分配线程槽位，避免逐个 emplace_back 触发 vector 扩容搬移 std::thread。
        for (std::size_t i = 0; i < worker_count; ++i) {
            workers_.emplace_back([this]() -> void { worker_loop(); });
        }
    }

    /// @brief 停止并 join 全部 worker（RAII 安全，无悬挂线程）。deferred 模式排空剩余队列。
    /// @note 豁免 bugprone-exception-escape：析构会加锁 / notify / join 并销毁 std::function 任务，这些
    /// 皆无 noexcept 规格——即 .clang-tidy 记录在案的 std::function 假告警面。析构期无调用方可回报，
    /// 就地吞掉只会静默丢错；同一份代码在 native 口径不报（口径差异见 CODING_STANDARDS.md §5.2）。
    /// NOLINTNEXTLINE(bugprone-exception-escape)
    ~ThreadPool() {
        {
            std::scoped_lock const lock(mutex_);
            stop_ = true;
        }
        if (deferred_) {
            // 与 worker 池析构语义对齐：stop 前排空已入队任务（worker 亦是 drain-until-empty）。
            while (drain_one()) {
            }
            return;
        }
        cv_.notify_all();
        for (std::thread &w : workers_) {
            if (w.joinable()) {
                w.join();
            }
        }
    }

    /// @brief 禁止拷贝构造：线程池持有 worker 线程与队列，身份不可复制。
    ThreadPool(const ThreadPool &) = delete;
    /// @brief 禁止拷贝赋值（同拷贝构造）。
    /// @return 无返回值语义（恒 delete）。
    auto operator=(const ThreadPool &) -> ThreadPool & = delete;
    /// @brief 禁止移动构造：worker 线程句柄与 this 捕获（worker_loop 回调）不可转移。
    ThreadPool(ThreadPool &&) = delete;
    /// @brief 禁止移动赋值（同移动构造）。
    /// @return 无返回值语义（恒 delete）。
    auto operator=(ThreadPool &&) -> ThreadPool & = delete;

    /// @brief 是否处于「任务只入队、由宿主 `pump()` 排空」的延迟模式。
    /// @return deferred_ 标记（构造期确定，运行期不变）。
    [[nodiscard]] auto is_deferred() const -> bool { return deferred_; }

    /// @brief 可中断的带时限等待：在内部互斥上 `cv_.wait_for(lock, d, [this]{ return stop_; })`。
    /// @details 供 `Task<T>::with_timeout` 的非 deferred 分支等场景使用——超时看守原本是
    ///         `std::this_thread::sleep_for(d)` 的裸睡眠，进程退出时线程池析构置 `stop_=true` +
    ///         `notify_all()` 无法唤醒它，导致析构 `join` 卡满整个超时窗口（实测 `default_pool`
    ///         单例析构让 `utest_net_http_binding` 进程退出静默 30s）。改为可中断等待后，析构的
    ///         `notify_all` 立即唤醒等待中的看守任务，不再阻塞退出。
    /// @tparam Rep 时长 `d` 的计数类型（如 `std::chrono::milliseconds` 底层的 `std::int64_t`）。
    /// @tparam Period 时长 `d` 的刻度周期（如 `std::milli` 等 `std::ratio`，表示每 tick 的秒数）。
    /// @param d 等待时长；正常运行（`stop_` 恒 false）下语义等同 `sleep_for(d)`，超时判定不受影响。
    /// @note deferred 模式（无后台线程可 wait）直接返回，不进入等待——`with_timeout` 的非 deferred
    ///       分支本就不会在 deferred 下调用，此处保护仅为防误用。
    template <typename Rep, typename Period>
    auto interruptible_wait_for(std::chrono::duration<Rep, Period> d) -> void {
        if (deferred_) {
            return;
        }
        std::unique_lock lock(mutex_);
        cv_.wait_for(lock, d, [this]() -> bool { return stop_; });
    }

    /// @brief 当前 worker 线程数（deferred 模式恒为 0）。
    /// @return workers_ 容器大小。
    [[nodiscard]] auto worker_count() const -> std::size_t { return workers_.size(); }

    /// @brief 延迟模式专用：在**当前线程**执行至多「进入时已入队」的任务（新入队任务
    /// 留待下一次 `pump()`，避免自我续命的任务饿死宿主帧）。
    /// @return 实际执行的任务数；非 deferred 模式恒返回 0。
    auto pump() -> std::size_t {
        if (!deferred_) {
            return 0;
        }
        std::size_t budget = 0;
        {
            std::scoped_lock const lock(mutex_);
            budget = queue_.size();
        }
        std::size_t ran = 0;
        for (std::size_t i = 0; i < budget; ++i) {
            if (!drain_one()) {
                break;
            }
            ++ran;
        }
        return ran;
    }

    /// @brief 当前排队未执行的任务数（近似值，仅供诊断）。
    /// @return 加锁瞬间 queue_ 的长度；出锁后可能立即变化，勿用于同步判断。
    [[nodiscard]] auto pending_count() const -> std::size_t {
        std::scoped_lock const lock(mutex_);
        return queue_.size();
    }

    /// @brief 提交一个 fire-and-forget 任务到队列。
    /// @param job 可执行体（被拷贝/移动到队列中）。异常会在 worker 内被吞掉并经由
    /// `std::terminate` 之前的最后一道屏障——实际由 `execute` 包裹捕获，
    /// 不向外传播；若需传播请用 `submit`（返回 `std::future`）。
    auto execute(std::function<void()> job) -> void {
        {
            std::scoped_lock const lock(mutex_);
            // 契约（见上方注释）：fire-and-forget 任务的异常在此吞掉，绝不跨出 worker 线程。
            queue_.emplace([job = std::move(job)]() mutable -> void {
                try {
                    job();
                } catch (...) {  // NOLINT(*-empty-catch)
                    // fire-and-forget：无处投递异常，吞掉即最后一道屏障
                }
            });
        }
        cv_.notify_one();
    }

    /// @brief 提交一个任务并返回 `std::future<R>` 取结果/异常（异常经 future 传播）。
    /// @tparam F 可调用体，返回 `R`（`void` 亦可）。
    /// @param f 可调用体（完美转发进任务包装，异常在任务内捕获后存入 promise）。
    /// @return 关联 promise 的 future；R 为 `std::invoke_result_t<F>`，`get()` 取结果或重抛异常。
    template <typename F>
    auto submit(F &&f) -> std::future<std::invoke_result_t<F>> {
        using R = std::invoke_result_t<F>;
        auto promise = std::make_shared<std::promise<R>>();
        std::future<R> fut = promise->get_future();
        execute([promise, f = std::forward<F>(f)]() mutable -> void {
            try {
                if constexpr (std::is_same_v<R, void>) {
                    f();
                    promise->set_value();
                } else {
                    promise->set_value(f());
                }
            } catch (...) {
                promise->set_exception(std::current_exception());
            }
        });
        return fut;
    }

    /// @brief 进程级默认线程池（Meyers 单例）：`au::async` / 协程均经它调度。
    /// 跨 TU 单实例（C++17 inline 语义）；程序退出时静态析构 join 全部 worker。
    /// @return 进程级唯一 ThreadPool 实例的引用（首次调用时惰性构造）。
    [[nodiscard]] static auto default_pool() -> ThreadPool & {
        // 惰性构造的函数内 static：首次调用才建，跨 TU 初始化顺序问题在此不存在（本检查的担心面）。
        // 仅浏览器口径命中——native 遍同一份代码不报（CODING_STANDARDS.md §5.2 的口径差异）。
        // NOLINTNEXTLINE(bugprone-dynamic-static-initializers)
        static ThreadPool instance(default_worker_count());
        return instance;
    }

  private:
    /// @brief 取并执行队首任务；队列空返回 false。异常屏障与 `execute` 包裹一致。
    auto drain_one() -> bool {
        std::function<void()> job;
        {
            std::scoped_lock const lock(mutex_);
            if (queue_.empty()) {
                return false;
            }
            job = std::move(queue_.front());
            queue_.pop();
        }
        job();  // 任务自带 try/catch（execute 包裹），异常不外溢。
        return true;
    }

    auto worker_loop() -> void {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this]() -> bool { return stop_ || !queue_.empty(); });
                if (stop_ && queue_.empty()) {
                    return;
                }
                job = std::move(queue_.front());
                queue_.pop();
            }
            job();  // 在 worker 线程执行；异常由 job 内部（execute 包裹）捕获，不跨出。
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::queue<std::function<void()>> queue_;
    std::vector<std::thread> workers_;
    bool stop_ = false;
    bool deferred_ = AURORA_COMPILE_TIME_DEFERRED;  ///< 延迟排空模式（见类头注释）
};

}  // namespace aurora
