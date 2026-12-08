#include "aurora/state/detail/reactor.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/aurora_assert.h"
#include "aurora/core/log.h"

namespace aurora::detail {
namespace {

/// @brief 当前线程的依赖收集器（作用域外为空）。
///
/// 以「函数内 `thread_local` + 访问器」提供，而非命名空间级可变全局变量——与
/// `src/aurora/event/focus.cpp` 的派发槽同形态：本状态是**求值上下文**（进入收集时
/// 设置、退出时复原），只由本文件的配对 RAII 对象读写，不该暴露成可寻址的全局设施。
[[nodiscard]] auto collector_slot() noexcept -> DepsCollector *& {
    thread_local DepsCollector *slot = nullptr;
    return slot;
}

/// @brief 来源节点的稳定身份分配器。
///
/// 函数内静态：初值是编译期常量，无静态初始化顺序问题；跨 TU 不可见，身份唯一性由
/// 「本文件是来源节点唯一定义处」保证，而不是靠一枚全局变量。
[[nodiscard]] auto next_source_id() -> std::atomic<std::uint64_t> & {
    static std::atomic<std::uint64_t> value{1};
    return value;
}

/// @brief 观察者的全局登记序号分配器（同上，函数内静态而非全局）。
[[nodiscard]] auto next_observer_seq() -> std::atomic<std::uint64_t> & {
    static std::atomic<std::uint64_t> value{1};
    return value;
}

/// @brief 观察者表长度越过该值时建立「身份 → 槽位」索引（此后退订不再逐条线性扫描）。
///
/// 阈值取 64：窄扇入源（多数状态被个位数 effect 订阅）留在线性摘除一侧，常数更小且零额外
/// 内存；越过阈值后线性扫描的代价才开始压过一次哈希查表。
constexpr std::size_t AURORA_SLOT_INDEX_BUILD_THRESHOLD = 64U;

/// @brief 观察者表长度回落到该值以下时释放索引。
///
/// 与建表阈值留出迟滞区间：单条边在阈值附近反复挂接 / 摘除时不会每次都重建整张索引。
constexpr std::size_t AURORA_SLOT_INDEX_DROP_THRESHOLD = 32U;

}  // namespace

auto current_collector() -> DepsCollector * { return collector_slot(); }

CollectorScope::CollectorScope(DepsCollector &collector) noexcept : previous_(collector_slot()) {
    collector_slot() = &collector;
}

CollectorScope::~CollectorScope() { collector_slot() = previous_; }

SuspendCollection::SuspendCollection() noexcept : previous_(collector_slot()) { collector_slot() = nullptr; }

SuspendCollection::~SuspendCollection() { collector_slot() = previous_; }

/// @brief 数组收缩的统一动作：目标为空时彻底清空，否则截到最高存活身份 + 1。
///
/// 用「拷贝 + swap」而非 `resize` + `shrink_to_fit`：后者是非绑定请求（实现可不缩容），
/// 而判据要求 size == capacity，必须确定性收缩。
/// @tparam T 数组元素类型。
/// @param arr 待收缩数组。
/// @param live 存活身份集合。
template <typename T>
auto shrink_one(std::vector<T> &arr, const std::set<std::uint64_t> &live) -> void {
    const std::size_t target = live.empty() ? 0U : static_cast<std::size_t>(*live.rbegin()) + 1U;
    if (arr.size() <= target) {
        return;
    }
    std::vector<T> compact(arr.begin(), arr.begin() + static_cast<std::ptrdiff_t>(target));
    arr.swap(compact);
}

Observer::Observer() : seq_(next_observer_seq().fetch_add(1)) { Engine::instance().register_observer(seq_); }

Observer::~Observer() {
    try {
        Engine::instance().unregister_observer(seq_);
    }
    // 析构不外抛：登记摘除或收缩的内存耗尽失败都不该把异常带出析构。
    // NOLINTNEXTLINE(bugprone-empty-catch) 静默收摊是本体的设计意图，不是漏处理
    catch (...) {
    }
}

SourceNode::SourceNode() : id_(next_source_id().fetch_add(1)) { Engine::instance().register_source(id_); }

SourceNode::~SourceNode() {
    try {
        Engine::instance().unregister_source(id_);
    }
    // 析构不外抛：同 ~Observer，登记摘除失败只放弃本次收缩。
    // NOLINTNEXTLINE(bugprone-empty-catch) 静默收摊是本体的设计意图，不是漏处理
    catch (...) {
    }
}

auto Engine::register_source(std::uint64_t id) -> void { live_sources_.insert(id); }

auto Engine::unregister_source(std::uint64_t id) -> void {
    live_sources_.erase(id);
    shrink_epoch_arrays();  // 检查本身 O(1)，条件不满足即返回；无需摊还节流
}

auto Engine::register_observer(std::uint64_t seq) -> void { live_observers_.insert(seq); }

auto Engine::unregister_observer(std::uint64_t seq) -> void {
    live_observers_.erase(seq);
    shrink_epoch_arrays();
}

auto Engine::shrink_epoch_arrays() -> void {
    if (in_delivery_) {
        return;
    }
    // 析构路径也会走到这里：缩容的临时分配可能抛 bad_alloc，而析构不得抛异常——
    // 内存耗尽时放弃本次收缩，语义仍正确（数组只是未收缩，不影响去重）。
    // 容量阈值按存活量的倍数给，小图保留 4096 槽位避免频繁缩容抖动；
    // 上界取下节说明的「最高存活身份 + 1」，不承诺 O(存活数)。
    try {
        if (seen_source_epoch_.size() > std::max<std::size_t>(4096U, live_sources_.size() * 4U)) {
            shrink_one(seen_source_epoch_, live_sources_);
        }
        if (seen_observer_epoch_.size() > std::max<std::size_t>(4096U, live_observers_.size() * 4U)) {
            shrink_one(seen_observer_epoch_, live_observers_);
        }
    } catch (...) {  // NOLINT(bugprone-empty-catch) 内存耗尽时放弃收缩即可，去重语义不受影响
    }
}

auto SourceNode::add_observer(Observer &observer) -> void {
    // 唯一性由登记侧保证：固定来源订阅在首跑前手动挂接一次，依赖替换对同一来源不再重复登记
    // （见 `RunRecord::replace_deps`）；派生节点的依赖替换两侧也按身份去重。故 Release 下这里
    // 只做一次 push_back，不做逐条扫描；断言只在 Debug 下复核契约，发现违约即中止。
#ifndef NDEBUG
    // 已建索引的宽扇入源用 O(1) 查表复核；否则逐条扫描——后者在越过建表阈值前规模有限。
    const bool duplicated = slot_index_ != nullptr
                                ? slot_index_->contains(&observer)
                                : std::find(observers_.begin(), observers_.end(), &observer) != observers_.end();
    AURORA_ASSERT(!duplicated, "observer registered twice on the same source");
#endif
    const std::size_t slot = observers_.size();
    observers_.push_back(&observer);
    if (slot_index_ != nullptr) {
        slot_index_->insert_or_assign(&observer, slot);
        return;
    }
    if (observers_.size() <= AURORA_SLOT_INDEX_BUILD_THRESHOLD) {
        return;
    }
    // 越过阈值：一次遍历建表，把此后每条边的退订从 O(n) 降到摊还 O(1)。
    slot_index_ = std::make_unique<std::unordered_map<const Observer *, std::size_t>>();
    slot_index_->reserve(observers_.size());
    for (std::size_t index = 0; index < observers_.size(); ++index) {
        slot_index_->insert_or_assign(observers_[index], index);
    }
}

auto SourceNode::remove_observer(Observer &observer) noexcept -> void {
    if (slot_index_ == nullptr) {
        // 窄扇入源：表只有个位数条目，线性摘除的常数小于一次查表。
        const auto removed = std::remove(observers_.begin(), observers_.end(), &observer);
        observers_.erase(removed, observers_.end());
        return;
    }
    // 宽扇入源：查到槽位后与末位交换再弹出——尾部整体前移与逐条扫描一并消失。
    // 被挪动的观察者改记新槽位即可：它的依赖边仍指向本源，槽位只存在于本源索引。
    const auto found = slot_index_->find(&observer);
    if (found == slot_index_->end()) {
        return;
    }
    const auto slot = found->second;
    const auto last = observers_.size() - 1U;
    if (slot != last) {
        Observer *moved = observers_[last];
        observers_[slot] = moved;
        if (const auto moved_entry = slot_index_->find(moved); moved_entry != slot_index_->end()) {
            moved_entry->second = slot;
        }
    }
    observers_.pop_back();
    slot_index_->erase(found);
    if (observers_.size() < AURORA_SLOT_INDEX_DROP_THRESHOLD) {
        slot_index_.reset();  // 只释放不分配：`noexcept` 路径上安全
    }
}

RunRecord::RunRecord(std::function<void()> fn) : fn_(std::move(fn)) {}

RunRecord::~RunRecord() { cancel(); }

auto RunRecord::on_invalidate() -> void { pending_ = true; }

auto RunRecord::add(SourceNode &src, std::uint64_t version) -> void {
    // 同一来源在一轮回调内重复读取只保留一条边：版本取最近一次读取，
    // 使「本轮是否真的变化」的判定与最后读数一致。宽扇入回调的读集合靠哈希索引定位，
    // 求值期不再逐条线性查重。
    if (const auto found = next_index_.find(&src); found != next_index_.end()) {
        next_[found->second].seen = version;
        return;
    }
    // 先落边再落索引：索引只允许指向已存在的元素，反向顺序在分配失败时会留下越界下标。
    const auto index = next_.size();
    next_.push_back(Dep{.node = src.shared_from_this(), .seen = version});
    next_index_.emplace(&src, index);
}

auto RunRecord::as_terminal() -> std::shared_ptr<RunRecord> { return shared_from_this(); }

auto RunRecord::cancel() noexcept -> void {
    if (cancelled_) {
        return;
    }
    cancelled_ = true;
    pending_ = false;
    // 首跑前手动挂接的观察者尚未进入 deps_，须单独摘除，否则取消后它仍留在来源的观察者表里。
    if (preregistered_ != nullptr) {
        preregistered_->remove_observer(*this);
        preregistered_ = nullptr;
    }
    for (const auto &dep : deps_) {
        if (dep.node) {
            dep.node->remove_observer(*this);
        }
    }
    deps_.clear();
    next_.clear();
    next_index_.clear();
}

auto RunRecord::replace_deps() -> void {
    // 两侧各自已去重：「旧有新无」摘观察者、「新有旧无」挂观察者，各做一次身份查表即可，
    // 免去双向嵌套线性查找。索引只用于存在性判定、从不遍历，故与分配地址无关；
    // 不用「排序后归并」——指针序本身随分配地址变化，排序只会在与结果无关的地方引入不确定性
    // （clang-tidy 的指针排序检查即针对此）。`deps_` 仍按读取序保存，对外依赖顺序不变。
    prev_index_.clear();
    prev_index_.reserve(deps_.size());
    for (const auto &dep : deps_) {
        prev_index_.insert(dep.node.get());
    }
    for (const auto &dep : deps_) {
        if (!next_index_.contains(dep.node.get())) {
            dep.node->remove_observer(*this);
        }
    }
    for (const auto &dep : next_) {
        // 首跑前已手动挂接的来源（固定来源订阅）这里不再重复登记；其余按「旧有新无」补挂。
        if (dep.node.get() == preregistered_ || prev_index_.contains(dep.node.get())) {
            continue;
        }
        dep.node->add_observer(*this);
    }
    // 预登记来源没被首跑读到（回调没有读取其固定来源）：摘除，避免观察者残留。
    if (preregistered_ != nullptr && !next_index_.contains(preregistered_)) {
        preregistered_->remove_observer(*this);
    }
    preregistered_ = nullptr;
    deps_ = std::move(next_);
    next_.clear();
    next_index_.clear();
    // 索引只服务本轮判定：留着会让键集持有已摘除来源的地址，下一轮虽先清空也无谓。
    prev_index_.clear();
}

auto RunRecord::execute() -> void {
    if (running_) {
        throw std::logic_error("run record reentered during execution");
    }
    running_ = true;
    next_.clear();
    next_index_.clear();
    CollectorScope const scope(*this);
    try {
        if (fn_) {
            fn_();
        }
    } catch (...) {
        running_ = false;
        throw;
    }
    replace_deps();
    running_ = false;
}

auto RunRecord::run_first() -> void {
    if (cancelled_) {
        return;
    }
    pending_ = false;
    // 首跑同样走引擎入口：入口外立即执行，回调内创建时排到当前轮之后，
    // 使首跑内的写入进入后续轮而不是打断当前求值栈。
    auto self = shared_from_this();
    Engine::instance().submit_job([self] { self->execute(); });
}

auto RunRecord::flush() -> void {
    if (cancelled_ || !pending_) {
        return;
    }
    pending_ = false;
    bool changed = false;
    for (auto &dep : deps_) {
        dep.node->ensure_fresh();
        if (dep.node->version() != dep.seen) {
            changed = true;
        }
    }
    if (!changed) {
        return;
    }
    try {
        execute();
    } catch (...) {
        pending_ = false;
        throw;
    }
}

auto Engine::instance() -> Engine & {
    static auto *engine = new Engine();  // 进程级常驻：覆盖静态销毁期的最后一次注销
    return *engine;
}

auto Engine::submit_job(std::function<void()> job) -> void {
    if (depth_ > 0) {
        jobs_.push_back({.fn = std::move(job), .chain = active_chain_});
        return;
    }
    run_direct(job);
}

auto Engine::run_direct(const std::function<void()> &job) -> void {
    if (depth_ > 0) {
        // 不预期（入口外才走直达）：退化回排队，语义与 submit_job 完全一致。
        jobs_.push_back({.fn = job, .chain = active_chain_});
        return;
    }
    ++depth_;
    try {
        run_job(job, {});
        while (!jobs_.empty()) {
            Job next = std::move(jobs_.front());
            jobs_.pop_front();
            run_job(next.fn, std::move(next.chain));
        }
    } catch (...) {
        jobs_.clear();
        active_chain_.clear();
        --depth_;
        throw;
    }
    active_chain_.clear();
    --depth_;
}

auto Engine::run_job(const std::function<void()> &fn, std::vector<std::uint64_t> chain) -> void {
    std::vector<std::uint64_t> saved = std::move(active_chain_);
    active_chain_ = std::move(chain);
    try {
        fn();
    } catch (...) {
        active_chain_ = std::move(saved);
        throw;
    }
    active_chain_ = std::move(saved);
}

// 传播阶段守卫：覆盖 mark + deliver，期间禁止收缩去重戳数组。
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): 局部 RAII 守卫，拷贝/移动禁用是有意设计
struct DeliveryGuard {
    bool *flag;
    explicit DeliveryGuard(bool &f) : flag(&f) { *flag = true; }
    ~DeliveryGuard() { *flag = false; }
    DeliveryGuard(const DeliveryGuard &) = delete;
    auto operator=(const DeliveryGuard &) -> DeliveryGuard & = delete;
};

auto Engine::write_committed(SourceNode &src) -> void {
    src.bump();
    pending_.clear();
    {
        DeliveryGuard guard{in_delivery_};
        // 纪元戳代替两个哈希集：每次提交不再逐边 insert/clear（后者会为每个元素分配与回收
        // 结点），只需一次自增；回绕时清零全部戳位以保证不误判。
        if (++epoch_ == 0) {
            std::fill(seen_source_epoch_.begin(), seen_source_epoch_.end(), 0);
            std::fill(seen_observer_epoch_.begin(), seen_observer_epoch_.end(), 0);
            epoch_ = 1;
        }
        mark(src, epoch_);
        deliver();
    }
    shrink_epoch_arrays();  // 守卫已解除：轮末兜底，此刻无在途遍历
}

auto Engine::mark(SourceNode &src, std::uint32_t epoch) -> void {
    const auto sid = static_cast<std::size_t>(src.id());
    if (seen_source_epoch_.size() <= sid) {
        seen_source_epoch_.resize(sid + 1, 0);
    }
    if (seen_source_epoch_[sid] == epoch) {
        return;
    }
    seen_source_epoch_[sid] = epoch;
    for (Observer *observer : src.observers()) {
        const auto oid = static_cast<std::size_t>(observer->seq());
        if (seen_observer_epoch_.size() <= oid) {
            seen_observer_epoch_.resize(oid + 1, 0);
        }
        if (seen_observer_epoch_[oid] == epoch) {
            continue;
        }
        seen_observer_epoch_[oid] = epoch;
        observer->on_invalidate();
        if (auto *downstream = observer->as_source(); downstream != nullptr) {
            mark(*downstream, epoch);
        } else if (auto record = observer->as_terminal(); record != nullptr) {
            pending_.push_back(std::move(record));
        }
    }
}

auto Engine::deliver() -> void {
    std::vector<std::shared_ptr<RunRecord>> batch = std::move(pending_);
    pending_.clear();
    // 批次规模是个位数（一次提交触达的终端数），`std::sort` 在该区间本就退化为插入排序；
    // 因果链查找的上界是嵌套深度。两者都不构成可测量开销，故保持全序 + 线性查找。
    std::sort(batch.begin(), batch.end(),
              [](const std::shared_ptr<RunRecord> &left, const std::shared_ptr<RunRecord> &right) -> bool {
                  return left->seq() < right->seq();
              });
    for (auto &record : batch) {
        if (!record || record->cancelled()) {
            continue;
        }
        if (std::find(active_chain_.begin(), active_chain_.end(), record->seq()) != active_chain_.end()) {
            AURORA_LOG_ERROR("state", "reactive feedback loop cut");
            continue;
        }
        active_chain_.push_back(record->seq());
        try {
            record->flush();
        } catch (const std::exception &error) {
            AURORA_LOG_ERROR("state", std::string("reactive delivery failed: ") + error.what());
        } catch (...) {
            AURORA_LOG_ERROR("state", "reactive delivery failed");
        }
        active_chain_.pop_back();
    }
}

}  // namespace aurora::detail
