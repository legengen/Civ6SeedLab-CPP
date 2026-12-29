#include "tasks.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <concepts>
#include <condition_variable>
#include <cstdlib>
#include <sqlite3.h>
#include <stdexcept>
#include <thread>

namespace seedlab::cli {
namespace {
using Count = std::uint64_t;
using Clock = std::chrono::steady_clock;
Count now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
void check(sqlite3 *db, int rc) {
    if (rc != SQLITE_OK) throw std::runtime_error(std::string("任务库操作失败：") + sqlite3_errmsg(db));
}
void execute(sqlite3 *db, const char *sql) {
    check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr));
}
struct Transaction {
    sqlite3 *db;
    bool done = false;
    explicit Transaction(sqlite3 *db) : db(db) { execute(db, "BEGIN IMMEDIATE"); }
    void commit() {
        execute(db, "COMMIT");
        done = true;
    }
    ~Transaction() {
        if (!done) sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
    }
};
struct Query {
    sqlite3 *db;
    sqlite3_stmt *q{};
    explicit Query(sqlite3 *db, const char *sql) : db(db) {
        check(db, sqlite3_prepare_v2(db, sql, -1, &q, nullptr));
    }
    ~Query() { sqlite3_finalize(q); }
    Query(const Query &) = delete;
    void bind(int i, const std::string &s) {
        check(db, sqlite3_bind_text(q, i, s.data(), int(s.size()), SQLITE_TRANSIENT));
    }
    void bind(int i, std::integral auto n) {
        if constexpr (std::is_unsigned_v<decltype(n)> && sizeof(n) >= 8)
            if (n > INT64_MAX) throw std::invalid_argument("任务计数超出范围");
        check(db, sqlite3_bind_int64(q, i, sqlite3_int64(n)));
    }
    void bind(int i, double x) { check(db, sqlite3_bind_double(q, i, x)); }
    bool next() {
        int rc = sqlite3_step(q);
        if (rc == SQLITE_ROW) return true;
        if (rc != SQLITE_DONE) check(db, rc);
        return false;
    }
    void run() {
        next();
        check(db, sqlite3_reset(q));
    }
    Count num(int i) { return sqlite3_column_int64(q, i); }
    std::string text(int i) {
        auto p = sqlite3_column_text(q, i);
        return p ? std::string(reinterpret_cast<const char *>(p), sqlite3_column_bytes(q, i)) : "";
    }
    void counters(int i, const Counters &c) {
        for (auto n : {c.maps, c.hits, c.rows, c.candidates, c.scheduled, c.trials, c.passed}) bind(i++, n);
    }
    Counters counters(int i) {
        return {num(i), num(i + 1), num(i + 2), num(i + 3), num(i + 4), num(i + 5), num(i + 6)};
    }
};
Task read_task(Query &q) {
    Task t;
    t.id = q.text(0);
    t.kind = q.text(1);
    t.title = q.text(2);
    t.engine = int(q.num(3));
    t.updated = q.num(4);
    t.total = q.num(5);
    t.list = q.num(6);
    t.first = sqlite3_column_int(q.q, 7);
    t.per_map = q.num(8);
    t.keep_all = q.num(9);
    t.prefer = q.text(10);
    t.header = q.text(11);
    t.error = q.text(12);
    t.revision = q.num(13);
    t.progress = {q.counters(14), q.counters(21), sqlite3_column_double(q.q, 28),
                  sqlite3_column_double(q.q, 29)};
    return t;
}
void open_file(sqlite3 **db, const std::filesystem::path &path) {
    const auto name = path.u8string();
    const int rc = sqlite3_open(reinterpret_cast<const char *>(name.c_str()), db);
    check(*db, rc);
}
std::filesystem::path data_dir() {
#ifdef _WIN32
    auto custom = _wgetenv(L"SEEDLAB_DATA_DIR");
#else
    auto custom = std::getenv("SEEDLAB_DATA_DIR");
#endif
    if (custom && *custom) return custom;
    return "seedlab-results";
}
} // 匿名命名空间
TaskStore::TaskStore() : folder(data_dir()) {
    if (std::filesystem::exists(folder / "seedlab.db")) connect();
}
TaskStore::~TaskStore() {
    sqlite3_close(db);
    sqlite3_close(lease);
}
void TaskStore::connect() {
    if (db) return;
    std::filesystem::create_directories(folder);
    try {
        // 同一数据目录只允许一个调度器。独立文件上的事务随进程退出释放，不靠过期时间猜测。
        open_file(&lease, folder / "seedlab.lock");
        if (sqlite3_exec(lease, "PRAGMA journal_mode=MEMORY; BEGIN IMMEDIATE", nullptr, nullptr, nullptr) !=
            SQLITE_OK)
            throw std::runtime_error("此目录的任务库正由另一窗口使用，请回到已打开的服务。");
        open_file(&db, folder / "seedlab.db");
        execute(db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;");
        int version;
        {
            Query q(db, "PRAGMA user_version");
            q.next();
            version = int(q.num(0));
        }
        if (version > 1) throw std::runtime_error("任务库版本较新，请使用新版筛选器");
        if (!version)
            execute(db, R"SQL(
            BEGIN;
            CREATE TABLE tasks(
              id TEXT PRIMARY KEY,kind TEXT NOT NULL,title TEXT,engine INTEGER,updated INTEGER,
              total INTEGER,is_list INTEGER,first_seed INTEGER,per_map INTEGER,keep_all INTEGER,
              prefer TEXT,header TEXT,error TEXT DEFAULT '',revision INTEGER DEFAULT 0,
              maps INTEGER DEFAULT 0,hits INTEGER DEFAULT 0,rows INTEGER DEFAULT 0,candidates INTEGER DEFAULT 0,
              scheduled INTEGER DEFAULT 0,trials INTEGER DEFAULT 0,passed INTEGER DEFAULT 0,
              safe_maps INTEGER DEFAULT 0,safe_hits INTEGER DEFAULT 0,safe_rows INTEGER DEFAULT 0,
              safe_candidates INTEGER DEFAULT 0,safe_scheduled INTEGER DEFAULT 0,safe_trials INTEGER DEFAULT 0,
              safe_passed INTEGER DEFAULT 0,seconds REAL DEFAULT 0,rate REAL DEFAULT 0,form TEXT NOT NULL);
            CREATE INDEX recent ON tasks(updated DESC,id DESC);
            CREATE TABLE active(kind TEXT PRIMARY KEY,id TEXT REFERENCES tasks(id) ON DELETE CASCADE);
            CREATE TABLE results(task TEXT REFERENCES tasks(id) ON DELETE CASCADE,seq INTEGER,csv TEXT,
              penalty REAL,t0 INTEGER,t1 INTEGER,t2 INTEGER,t3 INTEGER,t4 INTEGER,t5 INTEGER,t6 INTEGER,t7 INTEGER,
              PRIMARY KEY(task,seq)) WITHOUT ROWID;
            CREATE INDEX ranking ON results(task,penalty,t0,t1,t2,t3,t4,t5,t6,t7,seq) WHERE penalty IS NOT NULL;
            PRAGMA user_version=1;
            COMMIT;
        )SQL");
        // 派生索引不改变原始任务和 CSV。续跑撤销未完成后缀、删除任务时随原始行一起失效。
        execute(db, R"SQL(
            CREATE TABLE IF NOT EXISTS start_tiles(
              task TEXT,seq INTEGER,seed INTEGER,resources INTEGER,opening INTEGER,ley INTEGER,x INTEGER,y INTEGER,
              PRIMARY KEY(task,seq), FOREIGN KEY(task,seq) REFERENCES results(task,seq) ON DELETE CASCADE
            ) WITHOUT ROWID;
            CREATE INDEX IF NOT EXISTS by_tile ON start_tiles(task,seed,resources,opening,ley,x,y,seq);
            CREATE TABLE IF NOT EXISTS scan_schemes(
              task TEXT REFERENCES tasks(id) ON DELETE CASCADE,scheme INTEGER,name TEXT,group_count INTEGER,
              PRIMARY KEY(task,scheme)
            ) WITHOUT ROWID;
            CREATE TABLE IF NOT EXISTS scheme_rows(
              task TEXT,scheme INTEGER,pos INTEGER,seq INTEGER,PRIMARY KEY(task,scheme,pos),
              FOREIGN KEY(task,seq) REFERENCES results(task,seq) ON DELETE CASCADE
            ) WITHOUT ROWID;
            CREATE INDEX IF NOT EXISTS scheme_cascade ON scheme_rows(task,seq);
            CREATE TABLE IF NOT EXISTS scan_compute(
              task TEXT PRIMARY KEY REFERENCES tasks(id) ON DELETE CASCADE,revision INTEGER NOT NULL,
              requested TEXT NOT NULL,active TEXT NOT NULL,reason TEXT NOT NULL
            ) WITHOUT ROWID;
            CREATE TABLE IF NOT EXISTS scheme_templates(name TEXT PRIMARY KEY,form TEXT NOT NULL,updated INTEGER);
        )SQL");
    } catch (...) {
        sqlite3_close(db);
        sqlite3_close(lease);
        db = lease = nullptr;
        throw;
    }
}
std::string TaskStore::current(const std::string &kind) {
    std::lock_guard lock(mutex);
    if (!db) return {};
    Query q(db, "SELECT id FROM active WHERE kind=?");
    q.bind(1, kind);
    return q.next() ? q.text(0) : "";
}
Task TaskStore::get(const std::string &id, const std::string &kind, bool form) {
    std::lock_guard lock(mutex);
    if (id.empty()) return {};
    if (!db) throw std::invalid_argument("找不到任务");
    Query q(db, "SELECT * FROM tasks WHERE id=? AND kind=?");
    q.bind(1, id);
    q.bind(2, kind);
    if (!q.next()) throw std::invalid_argument("找不到此工作区的任务");
    Task t = read_task(q);
    if (form) t.form = q.text(30);
    if (kind == "scan") {
        Query run(db, "SELECT requested,active,reason FROM scan_compute WHERE task=? AND revision=?");
        run.bind(1, id);
        run.bind(2, t.revision);
        if (run.next()) t.compute = {run.text(0), run.text(1), run.text(2)};
    }
    if (t.prefer == "schemes") {
        // pos 是各自连续的分页下标。通过主键尾部读数，不在进度轮询时 COUNT 全表。
        Query info(db, "SELECT name,group_count,COALESCE((SELECT MAX(pos)+1 FROM scheme_rows r "
                       "WHERE r.task=s.task AND r.scheme=s.scheme),0) FROM scan_schemes s "
                       "WHERE task=? ORDER BY scheme");
        info.bind(1, id);
        while (info.next()) t.schemes.push_back({info.text(0), info.num(1), info.num(2)});
    }
    return t;
}
std::vector<Task> TaskStore::history(Count offset, unsigned limit) {
    std::lock_guard lock(mutex);
    std::vector<Task> result;
    if (!db) return result;
    Query q(db, "SELECT * FROM tasks ORDER BY updated DESC,id DESC LIMIT ? OFFSET ?");
    q.bind(1, limit);
    q.bind(2, offset);
    while (q.next()) result.push_back(read_task(q));
    return result;
}
void TaskStore::select(const Task &t) {
    Query q(db, "INSERT OR REPLACE INTO active(kind,id) VALUES(?,?)");
    q.bind(1, t.kind);
    q.bind(2, t.id);
    q.run();
    q.bind(1, std::string("last"));
    q.run();
}
void TaskStore::focus(const std::string &id) {
    if (id.empty()) return;
    std::lock_guard lock(mutex);
    Query q(db, "INSERT OR REPLACE INTO active(kind,id) VALUES('last',?)");
    q.bind(1, id);
    q.run();
}
void TaskStore::activate(const Task &t) {
    std::lock_guard lock(mutex);
    Transaction tx(db);
    select(t);
    tx.commit();
}
void TaskStore::create(const Task &t) {
    std::lock_guard lock(mutex);
    connect();
    Transaction tx(db);
    Query q(db, "INSERT INTO "
                "tasks(id,kind,title,engine,updated,total,is_list,first_seed,per_map,keep_all,prefer,"
                "header,form) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)");
    q.bind(1, t.id);
    q.bind(2, t.kind);
    q.bind(3, t.title);
    q.bind(4, t.engine);
    q.bind(5, now_ms());
    q.bind(6, t.total);
    q.bind(7, t.list);
    q.bind(8, t.first);
    q.bind(9, t.per_map);
    q.bind(10, t.keep_all);
    q.bind(11, t.prefer);
    q.bind(12, t.header);
    q.bind(13, t.form);
    q.run();
    if (!t.schemes.empty()) {
        Query info(db, "INSERT INTO scan_schemes VALUES(?,?,?,?)");
        unsigned i = 0;
        for (const auto &scheme : t.schemes) {
            info.bind(1, t.id);
            info.bind(2, ++i);
            info.bind(3, scheme.name);
            info.bind(4, scheme.groups);
            info.run();
        }
    }
    select(t);
    tx.commit();
}
void TaskStore::checkpoint(const std::string &id, const Checkpoint &p) {
    Query q(db, "UPDATE tasks SET maps=?,hits=?,rows=?,candidates=?,scheduled=?,trials=?,passed=?,"
                "safe_maps=?,safe_hits=?,safe_rows=?,safe_candidates=?,safe_scheduled=?,safe_trials=?,safe_"
                "passed=?,"
                "seconds=?,rate=?,updated=? WHERE id=?");
    q.counters(1, p.live);
    q.counters(8, p.safe);
    q.bind(15, p.seconds);
    q.bind(16, p.rate);
    q.bind(17, now_ms());
    q.bind(18, id);
    q.run();
}
void TaskStore::restart(Task &t) {
    std::lock_guard lock(mutex);
    Transaction tx(db);
    // 半张图可能已经输过多批结果。只撤回上次未完成的后缀，保留完整前缀及其排名。
    auto &p = t.progress;
    Query del(db, "DELETE FROM results WHERE task=? AND seq>=?");
    del.bind(1, t.id);
    del.bind(2, p.safe.rows);
    del.run();
    p.live = p.safe;
    p.rate = 0;
    checkpoint(t.id, p);
    Query q(db, "UPDATE tasks SET total=?,form=?,error='',revision=revision+1 WHERE id=?");
    q.bind(1, t.total);
    q.bind(2, t.form);
    q.bind(3, t.id);
    q.run();
    ++t.revision;
    select(t);
    tx.commit();
}
// 记录最近一段的实际执行方式，不改变任务表单，也不把旧记录误标为 GPU。
void TaskStore::set_compute(const Task &task, const ComputeRun &run) {
    std::lock_guard lock(mutex);
    Query q(db, "INSERT OR REPLACE INTO scan_compute VALUES(?,?,?,?,?)");
    q.bind(1, task.id);
    q.bind(2, task.revision);
    q.bind(3, run.requested);
    q.bind(4, run.active);
    q.bind(5, run.reason);
    q.run();
}
void TaskStore::save(const Task &task, const Checkpoint &p, const std::vector<RankedRow> &rows) {
    std::lock_guard lock(mutex);
    Transaction tx(db);
    if (!rows.empty()) {
        Query q(db, "INSERT INTO results VALUES(?,?,?,?,?,?,?,?,?,?,?,?)");
        std::optional<Query> link;
        std::vector<Count> next;
        if (!task.schemes.empty()) {
            link.emplace(db, "INSERT INTO scheme_rows VALUES(?,?,?,?)");
            next.resize(task.schemes.size() + 1);
            Query index(db, "SELECT COALESCE(MAX(pos)+1,0) FROM scheme_rows WHERE task=? AND scheme=?");
            index.bind(1, task.id);
            for (unsigned i = 0; i < next.size(); ++i) {
                index.bind(2, i);
                index.next();
                next[i] = index.num(0);
                check(db, sqlite3_reset(index.q));
            }
        }
        auto seq = p.live.rows - rows.size();
        for (const auto &r : rows) {
            q.bind(1, task.id);
            q.bind(2, seq);
            q.bind(3, r.csv);
            if (!task.prefer.empty() && !link) {
                q.bind(4, r.rank.penalty);
                for (int i = 0; i < 8; ++i) q.bind(5 + i, r.rank.tie[i]);
            }
            q.run();
            sqlite3_clear_bindings(q.q);
            if (link) {
                auto add = [&](unsigned id) {
                    link->bind(1, task.id);
                    link->bind(2, id);
                    link->bind(3, next.at(id)++);
                    link->bind(4, seq);
                    link->run();
                };
                if (r.first_match) add(0);
                add(r.scheme);
            }
            ++seq;
        }
    }
    checkpoint(task.id, p);
    tx.commit();
}
// 模板不含地图、进度和种子范围，与任务快照互不引用。更换本地网页端口也能复用。
std::vector<std::pair<std::string, std::string>> TaskStore::templates() {
    std::lock_guard lock(mutex);
    std::vector<std::pair<std::string, std::string>> result;
    if (!db) return result;
    Query q(db, "SELECT name,form FROM scheme_templates ORDER BY updated DESC,name");
    while (q.next()) result.emplace_back(q.text(0), q.text(1));
    return result;
}
void TaskStore::save_template(const std::string &name, const std::string &form) {
    std::lock_guard lock(mutex);
    connect();
    Query q(db, form.empty() ? "DELETE FROM scheme_templates WHERE name=?" :
                               "INSERT OR REPLACE INTO scheme_templates VALUES(?,?,?)");
    q.bind(1, name);
    if (!form.empty()) {
        q.bind(2, form);
        q.bind(3, now_ms());
    }
    q.run();
}
void TaskStore::fail(const std::string &id, const std::string &msg) {
    std::lock_guard lock(mutex);
    Query q(db, "UPDATE tasks SET error=? WHERE id=?");
    q.bind(1, msg);
    q.bind(2, id);
    q.run();
}
void TaskStore::rename(const Task &t, const std::string &name) {
    std::lock_guard lock(mutex);
    Query q(db, "UPDATE tasks SET title=? WHERE id=?");
    q.bind(1, name);
    q.bind(2, t.id);
    q.run();
}
void TaskStore::erase(const Task &t) {
    std::lock_guard lock(mutex);
    Query q(db, "DELETE FROM tasks WHERE id=?");
    q.bind(1, t.id);
    q.run();
}
std::vector<std::string> TaskStore::page(const std::string &id, Count offset, unsigned limit, bool ranked,
                                         int scheme, std::vector<Count> *sequences) {
    std::lock_guard lock(mutex);
    std::vector<std::string> rows;
    if (!db || id.empty()) return rows;
    if (scheme >= 0) {
        Query q(db, "SELECT r.csv FROM scheme_rows s JOIN results r ON r.task=s.task AND r.seq=s.seq "
                    "WHERE s.task=? AND s.scheme=? AND s.pos>=? ORDER BY s.pos LIMIT ?");
        q.bind(1, id);
        q.bind(2, scheme);
        q.bind(3, offset);
        q.bind(4, limit);
        while (q.next()) rows.push_back(q.text(0));
        return rows;
    }
    Query q(db, ranked ? "SELECT csv,seq FROM results WHERE task=? AND penalty IS NOT NULL ORDER BY "
                         "penalty,t0,t1,t2,t3,t4,t5,t6,t7,seq LIMIT ? OFFSET ?"
                       : "SELECT csv,seq FROM results WHERE task=? AND seq>=? ORDER BY seq LIMIT ?");
    q.bind(1, id);
    q.bind(2, ranked ? limit : offset);
    q.bind(3, ranked ? offset : limit);
    while (q.next()) {
        rows.push_back(q.text(0));
        if (sequences) sequences->push_back(q.num(1));
    }
    return rows;
}
namespace {
// 只读取聚合用的六个整数；跳过带引号的坐标列表等字段。按表头定位，兼容已有的反查任务。
struct StartColumns {
    std::array<int, 6> columns{};
    explicit StartColumns(std::string_view header) {
        constexpr std::string_view names[]{"地图种子", "资源量", "开局", "地脉", "出生X", "出生Y"};
        columns.fill(-1);
        for (int i = 0; !header.empty(); ++i) {
            auto name = take_csv_field(header);
            for (int k = 0; k < int(columns.size()); ++k)
                if (name == names[k]) columns[k] = i;
        }
        for (int c : columns)
            if (c < 0) throw std::invalid_argument("此任务缺少出生坐标或地图参数，无法展示分布");
    }
    void bind(Query &insert, std::string_view line) const {
        int found = 0;
        for (int i = 0; !line.empty(); ++i) {
            auto value = take_csv_field(line);
            for (int k = 0; k < int(columns.size()); ++k) {
                if (i != columns[k]) continue;
                int v{};
                auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), v);
                if (ec != std::errc{} || end != value.data() + value.size())
                    throw std::invalid_argument("反查结果中的地图参数或出生坐标无效");
                insert.bind(3 + k, v);
                if (++found == int(columns.size())) return;
            }
        }
        throw std::invalid_argument("反查结果缺少完整的出生坐标");
    }
};
} // 匿名命名空间
StartDistribution TaskStore::distribution(const Task &t, Count rows, std::optional<Count> group,
                                          std::optional<std::pair<int, int>> point, Count offset,
                                          unsigned limit) {
    std::lock_guard lock(mutex);
    if (t.kind != "starts" || !rows || rows > t.progress.live.rows)
        throw std::invalid_argument("没有对应的已保存出生方案");
    StartDistribution result;
    {
        Query last(db, "SELECT COALESCE(MAX(seq)+1,0) FROM start_tiles WHERE task=?");
        last.bind(1, t.id);
        last.next();
        result.indexed = std::min(rows, last.num(0));
    }
    // 只在查看分布时增量构建。每次最多索引两万行，释放服务线程给暂停和进度轮询。
    if (result.indexed < rows) {
        StartColumns columns(t.header);
        Transaction tx(db);
        Query source(
            db, "SELECT seq,csv FROM results WHERE task=? AND seq>=? AND seq<? ORDER BY seq LIMIT 20000");
        source.bind(1, t.id);
        source.bind(2, result.indexed);
        source.bind(3, rows);
        Query insert(db, "INSERT INTO start_tiles VALUES(?,?,?,?,?,?,?,?)");
        insert.bind(1, t.id);
        const auto before = result.indexed;
        while (source.next()) {
            if (source.num(0) != result.indexed) throw std::runtime_error("反查结果序号不连续");
            insert.bind(2, result.indexed++);
            columns.bind(insert, source.text(1));
            insert.run();
        }
        if (before == result.indexed) throw std::runtime_error("找不到反查结果行");
        tx.commit();
        if (result.indexed < rows) return result;
    }
    // 详情只读所选图层、格子和当前页；即使后台仍有新行提交也不超出本次快照。
    if (point) {
        if (!group || *group >= rows) throw std::invalid_argument("请指定地图图层");
        Query q(db, R"SQL(
            SELECT r.csv FROM start_tiles s JOIN results r ON r.task=s.task AND r.seq=s.seq
            WHERE s.task=? AND (s.seed,s.resources,s.opening,s.ley)=(
              SELECT seed,resources,opening,ley FROM start_tiles WHERE task=? AND seq=?)
              AND s.x=? AND s.y=? AND s.seq<? ORDER BY s.seq LIMIT ? OFFSET ?
        )SQL");
        q.bind(1, t.id);
        q.bind(2, t.id);
        q.bind(3, *group);
        q.bind(4, point->first);
        q.bind(5, point->second);
        q.bind(6, rows);
        q.bind(7, limit);
        q.bind(8, offset);
        result.group = *group;
        while (q.next()) result.rows.push_back(q.text(0));
        return result;
    }
    Query layers(db, "SELECT MIN(seq),COUNT(*),seed,resources,opening,ley FROM start_tiles "
                     "WHERE task=? AND seq<? GROUP BY seed,resources,opening,ley ORDER BY MIN(seq)");
    layers.bind(1, t.id);
    layers.bind(2, rows);
    while (layers.next())
        result.layers.push_back({layers.num(0), layers.num(1), sqlite3_column_int(layers.q, 2),
                                 int(layers.num(3)), int(layers.num(4)), int(layers.num(5))});
    if (result.layers.empty()) throw std::invalid_argument("没有可展示的出生点");
    result.group = group.value_or(result.layers.front().group);
    const auto it = std::find_if(result.layers.begin(), result.layers.end(),
                                 [&](const auto &l) { return l.group == result.group; });
    if (it == result.layers.end()) throw std::invalid_argument("找不到指定的地图图层");
    Query sample(db, "SELECT csv FROM results WHERE task=? AND seq=?");
    sample.bind(1, t.id);
    sample.bind(2, result.group);
    if (!sample.next()) throw std::runtime_error("找不到图层参数");
    result.sample = sample.text(0);
    Query points(db, "SELECT x,y,COUNT(*) FROM start_tiles WHERE task=? AND seed=? AND resources=? "
                     "AND opening=? AND ley=? AND seq<? GROUP BY x,y ORDER BY COUNT(*) DESC,y,x");
    points.bind(1, t.id);
    points.bind(2, it->seed);
    points.bind(3, it->resources);
    points.bind(4, it->opening);
    points.bind(5, it->ley);
    points.bind(6, rows);
    while (points.next()) result.points.push_back({int(points.num(0)), int(points.num(1)), points.num(2)});
    return result;
}
// 扫描线程只追加到有界缓冲区。独立线程定期交换缓冲并在同一事务内写结果和断点。
void run_task(TaskStore &store, const Task &task, const Options &options, std::stop_source stop,
              SearchStats &stats) {
    using namespace std::chrono_literals;
    std::mutex gate;
    std::condition_variable cv;
    Checkpoint current = task.progress;
    const auto base = current.safe;
    std::vector<RankedRow> pending;
    bool done = false, dirty = false;
    std::exception_ptr failure;
    auto start = Clock::now();
    std::jthread writer([&] {
        try {
            std::unique_lock lock(gate);
            for (;;) {
                cv.wait_for(lock, 350ms, [&] { return done || pending.size() >= 1024; });
                if (!dirty && !done) continue;
                const auto last = done;
                dirty = false;
                auto snapshot = current;
                std::vector<RankedRow> rows;
                rows.swap(pending);
                lock.unlock();
                cv.notify_all();
                store.save(task, snapshot, rows);
                if (last) return;
                lock.lock();
            }
        } catch (...) {
            std::lock_guard lock(gate);
            failure = std::current_exception();
            stop.request_stop();
            cv.notify_all();
        }
    });
    auto update = [&](const ScanUpdate &u) {
        std::unique_lock lock(gate);
        cv.wait(lock, [&] { return failure || pending.size() < 2048; });
        if (failure) std::rethrow_exception(failure);
        auto &live = current.live;
        if (!u.ranked.empty()) {
            pending.insert(pending.end(), u.ranked.begin(), u.ranked.end());
            live.rows += u.ranked.size();
        } else {
            auto text = u.rows;
            while (!text.empty()) {
                const auto pos = text.find('\n');
                if (pos) {
                    pending.push_back({Rank{}, std::string(text.substr(0, pos))});
                    ++live.rows;
                }
                if (pos == text.npos) break;
                text.remove_prefix(pos + 1);
            }
        }
        live.maps = base.maps + u.completed;
        live.hits = base.hits + u.hits;
        live.candidates = stats.candidates;
        live.scheduled = stats.scheduled;
        live.trials = stats.trials;
        live.passed = stats.passed;
        current.seconds =
            task.progress.seconds + std::chrono::duration<double>(Clock::now() - start).count();
        current.rate = u.rate;
        if (u.checkpoint) {
            // 全局原子计数含其他线程在途地图，不能充当完整前缀的反查计数。
            auto &safe = current.safe;
            safe.maps = base.maps + u.checkpoint;
            safe.hits = live.hits;
            safe.rows = live.rows;
            safe.candidates += u.block_trials != 0;
            safe.trials += u.block_trials;
            safe.scheduled = safe.trials;
            safe.passed += u.block_passed;
        }
        dirty = true;
        if (pending.size() >= 1024) cv.notify_all();
    };
    std::exception_ptr computation;
    try {
        if (task.kind == "scan")
            web_scan(options, update, stop.get_token(), stats, task.compute.requested,
                     [&](const ComputeRun &run) { store.set_compute(task, run); });
        else
            batch(options, update, stop.get_token(), &stats);
    } catch (...) {
        computation = std::current_exception();
    }
    {
        std::lock_guard lock(gate);
        done = true;
    }
    cv.notify_all();
    writer.join();
    if (failure) std::rethrow_exception(failure);
    if (computation) std::rethrow_exception(computation);
}
} // 命名空间 seedlab::cli
