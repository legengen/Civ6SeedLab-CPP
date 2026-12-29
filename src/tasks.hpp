#pragma once
#include "compute.hpp"
#include <mutex>
#include <optional>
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
    struct SchemeInfo {
        std::string name;
        std::uint64_t groups{}, hits{};
    };
    std::vector<SchemeInfo> schemes;
    std::string id, kind, title, form, header, prefer, error;
    int engine = task_engine;
    bool list{}, keep_all{};
    std::int32_t first{};
    std::uint64_t total{}, per_map{}, updated{}, revision{};
    Checkpoint progress;
    ComputeRun compute;
};
// 同一张图的不同天然资源层分别展示。组号使用该层第一条结果的序号，不占用地图种子值。
struct StartLayer {
    std::uint64_t group{}, count{};
    int seed{}, resources{}, opening{}, ley{};
};
struct StartPoint {
    int x{}, y{};
    std::uint64_t count{};
};
struct StartDistribution {
    std::uint64_t indexed{}, group{};
    std::vector<StartLayer> layers;
    std::vector<StartPoint> points;
    std::string sample;
    std::vector<std::string> rows;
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
    void set_compute(const Task &, const ComputeRun &);
    void save(const Task &, const Checkpoint &, const std::vector<RankedRow> &);
    StartDistribution distribution(const Task &, std::uint64_t rows, std::optional<std::uint64_t> group,
                                   std::optional<std::pair<int, int>> point, std::uint64_t offset,
                                   unsigned limit);
    void fail(const std::string &, const std::string &);
    void rename(const Task &, const std::string &);
    void erase(const Task &);
    std::vector<std::pair<std::string, std::string>> templates();
    void save_template(const std::string &name, const std::string &form);
    std::vector<std::string> page(const std::string &, std::uint64_t offset, unsigned limit, bool ranked,
                                  int scheme = -1, std::vector<std::uint64_t> *sequences = nullptr);
};
void run_task(TaskStore &, const Task &, const Options &, std::stop_source, SearchStats &);
} // 命名空间 seedlab::cli
