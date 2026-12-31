// Storage facade demo (non-control, three sections):
//   1 Default      - put/get/remove/list/contains/clear on an in-memory Storage.
//   2 Options      - backends (MemoryBackend / FilesystemBackend / optional Sqlite under AURORA_ENABLE_STORAGE_SQLITE),
//                    JSON / StorageBytes / serializable record, transaction, on_change, async Task signatures,
//                    encryption hook.
//   3 Combinations - 1) transfer account_a/account_b: commit updates both; failure mid-transaction rolls back both;
//                    2) memory vs fs backend rebuilt instance: memory loses data, fs temp dir keeps it after flush;
//                    3) on_change log + RAII Subscription unsubscribe toggle; SQLite conditional compile card.
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/storage/fs_backend.h"
#include "aurora/storage/memory_backend.h"
#include "aurora/storage/storage.h"
#ifdef AURORA_ENABLE_STORAGE_SQLITE
#include "aurora/storage/sqlite_backend.h"
#endif
#include "demo_common.h"

namespace aus = au::storage;

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

auto demo_dir() -> std::filesystem::path {
    return std::filesystem::temp_directory_path() / "aurora_demo_storage_scope";
}

auto op_name(aus::StorageChange::Operation op) -> const char * {
    switch (op) {
        case aus::StorageChange::Operation::Put:
            return "Put";
        case aus::StorageChange::Operation::Remove:
            return "Remove";
        case aus::StorageChange::Operation::Clear:
            return "Clear";
        case aus::StorageChange::Operation::Batch:
            return "Batch";
    }
    return "?";
}

auto read_json(const aus::Storage &s, const std::string &id, const char *fallback) -> std::string {
    const auto r = s.get(id);
    if (!r.ok()) {
        return fallback;
    }
    const std::string dumped = au::json::dump(r.value()).value_or("");
    return dumped;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto mem = std::make_shared<aus::Storage>(aus::Storage::create(std::make_unique<aus::MemoryBackend>()));
    auto def_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"storage: empty"});
    auto def_refresh = [mem, def_out]() -> void {
        const auto list = mem->list();
        const auto v = mem->get("greeting");
        def_out->set(au::LocalizedString{
            "get(greeting)=" +
            (v.ok() ? au::json::dump(v.value()).value_or("") : "Err:" + std::string{v.error().code()}) + " contains=" +
            std::string{(mem->contains("greeting").ok() && mem->contains("greeting").value()) ? "true" : "false"} +
            " list.size=" + std::to_string(list.ok() ? list.value().size() : 0)});
    };
    au::Node default_body = au::Column{
        GradientTitle{"Storage"},
        au::Text{"1 Default - Storage::create(std::make_unique<MemoryBackend>()) : id -> value facade"},
        au::Row{
            mk_btn("put greeting = 'hello'",
                   [mem, def_refresh]() {
                       (void)mem->put("greeting", au::json::Value("hello"));
                       def_refresh();
                   }),
            mk_btn("put answer = 42",
                   [mem, def_refresh]() {
                       (void)mem->put("answer", au::json::Value(42));
                       def_refresh();
                   }),
            mk_btn("remove greeting",
                   [mem, def_refresh]() {
                       (void)mem->remove("greeting");
                       def_refresh();
                   }),
            mk_btn("clear all",
                   [mem, def_refresh]() {
                       (void)mem->clear();
                       def_refresh();
                   }),
        },
        au::Text{au::TextProps().set_content(*def_out)},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - three backends"));
    props.emplace_back(
        au::Text{"MemoryBackend: Storage::create(std::make_unique<MemoryBackend>()) - volatile map, snapshot rollback "
                 "transaction (used by tests / ephemeral data)"});
    props.emplace_back(
        au::Text{"FilesystemBackend: Storage::create(FilesystemOptions{root, auto_create_dir=true, "
                 "cross_process_lock=false, encryption}) - always available, zero deps"});
#ifdef AURORA_ENABLE_STORAGE_SQLITE
    props.emplace_back(
        au::Text{"SqliteBackend: enabled in this build (AURORA_ENABLE_STORAGE_SQLITE) via "
                 "Storage::create(SqliteOptions{...}); true BEGIN/COMMIT/ROLLBACK transaction"});
#else
    props.push_back(
        au::Text{"SqliteBackend: not compiled in this build - AURORA_ENABLE_STORAGE_SQLITE is not defined; "
                 "Storage::create(SqliteOptions) is under #ifdef"});
#endif
    props.push_back(demo_prop_label("value models"));
    props.emplace_back(
        au::Text{"JSON: put(id, json::Value) / get(id)->Result<json::Value>; StorageValue = variant<json::Value, "
                 "StorageBytes>"});
    props.emplace_back(
        au::Text{"raw binary: put(id, StorageBytes=vector<std::byte>) / get_bytes(id)->Result<StorageBytes> / "
                 "get_value(id)->Result<StorageValue>"});
    props.emplace_back(
        au::Text{"typed records: put<T>/get<T> via storage/serializable.h ADL storage_type_name / storage_version / "
                 "storage_to_json / storage_from_json (or binary specialization); stored in "
                 "StorageRecord{id,type,version,encoding,mtime,payload,blob_ref}"});
    props.emplace_back(
        au::Text{"put_record / get_record expose the envelope directly; flush() forces backend sync where supported; "
                 "list/contains/remove/clear manage ids"});
    {
        auto raw = std::make_shared<aus::Storage>(aus::Storage::create(std::make_unique<aus::MemoryBackend>()));
        std::vector<std::byte> bytes{std::byte{0xDE}, std::byte{0xAD}, std::byte{0xBE}, std::byte{0xEF}};
        (void)raw->put("blob", bytes);
        const auto got = raw->get_bytes("blob");
        const auto val = raw->get_value("blob");
        const auto js = raw->put("obj", au::json::Value(123));
        props.emplace_back(
            au::Text{"live: put('blob', StorageBytes{DE AD BE EF}) -> get_bytes size=" +
                     std::to_string(got.ok() ? got.value().size() : 0) + " get_value holds bytes=" +
                     ((val.ok() && std::holds_alternative<aus::StorageBytes>(val.value())) ? "true" : "false") +
                     " put json ok=" + (js.ok() ? "true" : "false")});
    }
    props.push_back(demo_prop_label("transaction / on_change / async / encryption"));
    props.emplace_back(
        au::Text{"transaction(func(Storage&)->Result<void>): non-ok result rolls back on MemoryBackend (snapshot) and "
                 "SqliteBackend (BEGIN/ROLLBACK); FilesystemBackend documents no atomic rollback"});
    props.emplace_back(
        au::Text{"on_change(StorageChangeCallback)->Subscription RAII; StorageChange{op=Put|Remove|Clear|Batch, id}; "
                 "transaction success emits one Batch (per-op events suppressed), failure emits none"});
    props.emplace_back(
        au::Text{"async_put/async_get/async_get_value/async_remove/async_list return aurora::Task<...>; register "
                 "continuation with Task::then(callback) delivered through MainQueue"});
    props.emplace_back(
        au::Text{"Storage::create(backend, StorageEncryptionOptions, key_file): static encryption decorator; "
                 "enabled=false default plaintext, Keystore/HostProvided/custom_sealer (storage/storage_crypto.h)"});
    au::Node props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    comb.push_back(
        demo_prop_label("3 Combinations 1 - transaction commit vs mid-way failure rollback (account_a / account_b)"));
    auto bank = std::make_shared<aus::Storage>(aus::Storage::create(std::make_unique<aus::MemoryBackend>()));
    (void)bank->put("account_a", au::json::Value(100));
    (void)bank->put("account_b", au::json::Value(50));
    auto bank_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"accounts: A=100 B=50"});
    auto bank_refresh = [bank, bank_out]() -> void {
        bank_out->set(au::LocalizedString{"accounts: A=" + read_json(*bank, "account_a", "?") +
                                          " B=" + read_json(*bank, "account_b", "?")});
    };
    comb.emplace_back(au::Row{
        mk_btn("commit transfer 30 A->B",
               [bank, bank_refresh]() {
                   const auto r = bank->transaction([](const aus::Storage &inner) -> au::Result<void> {
                       const auto a = inner.get("account_a");
                       const auto b = inner.get("account_b");
                       const int av = a.ok() && a.value().as_int().value_or(0);
                       const int bv = b.ok() && b.value().as_int().value_or(0);
                       auto r1 = inner.put("account_a", au::json::Value(av - 30));
                       if (!r1.ok()) {
                           return r1;
                       }
                       return inner.put("account_b", au::json::Value(bv + 30));
                   });
                   (void)r;
                   bank_refresh();
               }),
        mk_btn("fail mid-transaction (put A then return error)",
               [bank, bank_refresh]() {
                   const auto r = bank->transaction([](const aus::Storage &inner) -> au::Result<void> {
                       (void)inner.put("account_a", au::json::Value(999));
                       return au::Result<void>{
                           au::make_error_raw(au::ErrorCode::GeneralUnknown, "demo simulated transfer failure")};
                   });
                   (void)r;
                   bank_refresh();
               }),
        mk_btn("reset 100 / 50",
               [bank, bank_refresh]() {
                   (void)bank->put("account_a", au::json::Value(100));
                   (void)bank->put("account_b", au::json::Value(50));
                   bank_refresh();
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*bank_out)});
    comb.emplace_back(
        au::Text{"MemoryBackend snapshot rollback: failed transaction's put(account_a,999) is undone so both keys stay "
                 "unchanged; successful transaction emits one Batch event."});

    // 3.2 memory vs fs
    comb.push_back(demo_prop_label("3 Combinations 2 - memory vs filesystem backend after rebuilding instance"));
    auto cmp_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"compare: press buttons"});
    comb.emplace_back(au::Row{
        mk_btn("memory: write 'm' then rebuild instance",
               [cmp_out]() {
                   auto s1 = aus::Storage::create(std::make_unique<aus::MemoryBackend>());
                   (void)s1.put("k", au::json::Value("memory-value"));
                   const std::string before = read_json(s1, "k", "<missing>");
                   auto s2 = aus::Storage::create(std::make_unique<aus::MemoryBackend>());
                   const std::string after = read_json(s2, "k", "<missing>");
                   cmp_out->set(au::LocalizedString{"memory: before rebuild=" + before + " -> new instance=" + after +
                                                    " (volatile, gone)"});
               }),
        mk_btn("fs: write 'fs' + flush, rebuild same temp dir",
               [cmp_out]() {
                   const auto dir = demo_dir();
                   std::error_code ec;
                   std::filesystem::remove_all(dir, ec);
                   aus::FilesystemOptions fo{};
                   fo.root = dir;
                   auto r1 = aus::Storage::create(fo);
                   if (!r1.ok()) {
                       cmp_out->set(
                           au::LocalizedString{std::string{"fs: open failed "} + std::string{r1.error().code()}});
                       return;
                   }
                   {
                       auto s1 = std::move(r1.value());
                       (void)s1.put("k", au::json::Value("fs-value"));
                       (void)s1.flush();
                   }
                   auto r2 = aus::Storage::create(fo);
                   if (!r2.ok()) {
                       cmp_out->set(
                           au::LocalizedString{std::string{"fs: reopen failed "} + std::string{r2.error().code()}});
                       return;
                   }
                   const std::string after = read_json(r2.value(), "k", "<missing>");
                   cmp_out->set(au::LocalizedString{"fs: before rebuild=fs-value -> new instance=" + after +
                                                    " (persisted under temp demo dir)"});
               }),
        mk_btn("clean temp demo storage dir",
               [cmp_out]() {
                   std::error_code ec;
                   std::filesystem::remove_all(demo_dir(), ec);
                   cmp_out->set(au::LocalizedString{std::string{"cleanup: "} + (ec ? "io-error" : "removed temp dir")});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*cmp_out)});
    comb.emplace_back(au::Text{"FilesystemBackend points to an exclusive temp directory: " + demo_dir().string() +
                               " (never production storage)."});

    // 3.3 on_change subscription toggle
    comb.push_back(demo_prop_label("3 Combinations 3 - on_change log + Subscription RAII unsubscribe"));
    auto log_storage = std::make_shared<aus::Storage>(aus::Storage::create(std::make_unique<aus::MemoryBackend>()));
    auto log_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"change log: (empty)"});
    auto log_lines = std::make_shared<std::vector<std::string>>();
    auto sub = std::make_shared<au::Subscription>(
        log_storage->on_change([log_text, log_lines](const aus::StorageChange &ch) -> void {
            log_lines->push_back(std::string{"op="} + op_name(ch.op) + " id=" + (ch.id.empty() ? "<none>" : ch.id));
            std::string all;
            for (const auto &l : *log_lines) {
                all += l + "; ";
            }
            log_text->set(au::LocalizedString{all.empty() ? "change log: (empty)" : "change log: " + all});
        }));
    comb.emplace_back(au::Row{
        mk_btn("write key1=1", [log_storage]() { (void)log_storage->put("key1", au::json::Value(1)); }),
        mk_btn("remove key1", [log_storage]() { (void)log_storage->remove("key1"); }),
        mk_btn("transaction batch write key2/key3",
               [log_storage]() {
                   (void)log_storage->transaction([](const aus::Storage &inner) -> au::Result<void> {
                       auto r = inner.put("key2", au::json::Value(2));
                       if (!r.ok()) {
                           return r;
                       }
                       return inner.put("key3", au::json::Value(3));
                   });
               }),
        mk_btn("drop Subscription (unsubscribe)", [sub]() { (*sub).reset(); }),
        mk_btn("re-subscribe new Subscription",
               [log_storage, sub, log_text, log_lines]() {
                   if (sub && (*sub).active()) {
                       log_text->set(au::LocalizedString{"change log: already subscribed"});
                       return;
                   }
                   *sub = log_storage->on_change([log_text, log_lines](const aus::StorageChange &ch) -> void {
                       log_lines->push_back(std::string{"op="} + op_name(ch.op) +
                                            " id=" + (ch.id.empty() ? "<none>" : ch.id));
                       std::string all;
                       for (const auto &l : *log_lines) {
                           all += l + "; ";
                       }
                       log_text->set(au::LocalizedString{"change log: " + all});
                   });
                   log_text->set(au::LocalizedString{"change log: re-subscribed, next write will append"});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*log_text)});
    comb.emplace_back(
        au::Text{"Subscription is move-only RAII: reset() destroys it and later operations no longer invoke the old "
                 "callback; success transaction emits one Batch."});

    // SQLite conditional card
    comb.push_back(demo_prop_label("SQLite backend card (compile-time switch)"));
#ifdef AURORA_ENABLE_STORAGE_SQLITE
    {
        aus::SqliteOptions so{};
        so.path = (demo_dir() / "demo.db").string();
        auto sq = aus::Storage::create(so);
        comb.emplace_back(au::Text{
            sq.ok()
                ? "AURORA_ENABLE_STORAGE_SQLITE=ON : Storage::create(SqliteOptions) opened temp sqlite db successfully"
                : std::string{"AURORA_ENABLE_STORAGE_SQLITE=ON but open failed: "} + std::string{sq.error().code()}});
    }
#else
    comb.push_back(
        au::Text{"Current build has AURORA_ENABLE_STORAGE_SQLITE disabled; SqliteBackend APIs are compiled out (no "
                 "undefined symbols referenced)."});
#endif

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "Storage · Aurora Demo", 1040.0F, 1120.0F, "storage");
}
