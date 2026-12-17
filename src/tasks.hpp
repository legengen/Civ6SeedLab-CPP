#pragma once
#include "cli.hpp"
#include <mutex>
struct sqlite3;

namespace seedlab::cli {
// 生成规则、评分或行格式发生不兼容变化时递增。旧任务仍可浏览和导出。
inline constexpr int task_engine = 1;
inline constexpr std::uint64_t seed_space = 1ULL << 32;
struct Counters {
    std::uint64_t maps{}, hits{}, rows{}, candidates{}, scheduled{}, trials{}, passed{};
};
struct Checkpoint {
    Counters live, safe;
    double seconds{}, rate{};
};
struct Task {
    std::string id, kind, title, form, header, prefer, error;
    int engine = task_engine;
    bool list{}, keep_all{};
    std::int32_t first{};
    std::uint64_t total{}, per_map{}, updated{}, revision{};
    Checkpoint progress;
};
// SQLite 是网页结果的唯一数据源。查询只取一页，下载按页流式发送。
class TaskStore {
    std::mutex mutex;
    sqlite3 *db{}, *lease{};
    void connect();
    void select(const Task &);
    void checkpoint(const std::string &, const Checkpoint &);

  public:
    const std::filesystem::path folder;
    TaskStore();
    ~TaskStore();
    TaskStore(const TaskStore &) = delete;
    TaskStore &operator=(const TaskStore &) = delete;
    std::string current(const std::string &kind);
    Task get(const std::string &id, const std::string &kind, bool form = false);
    std::vector<Task> history(std::uint64_t offset, unsigned limit);
    void activate(const Task &);
    void focus(const std::string &id);
    void create(const Task &);
    void restart(Task &);
    void save(const Task &, const Checkpoint &, const std::vector<RankedRow> &);
    void fail(const std::string &, const std::string &);
    void rename(const Task &, const std::string &);
    void erase(const Task &);
    std::vector<std::string> page(const std::string &, std::uint64_t offset, unsigned limit, bool ranked);
};
void run_task(TaskStore &, const Task &, const Options &, std::stop_source, SearchStats &);
} // 命名空间 seedlab::cli
