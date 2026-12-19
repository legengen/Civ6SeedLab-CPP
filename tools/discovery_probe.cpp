#include "discovery.hpp"
#include "options.hpp"
#include "rules.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <psapi.h>
#else
#include <sys/resource.h>
#endif

using namespace seedlab;
using namespace seedlab::discovery;
namespace {
using Clock = std::chrono::steady_clock;
using Count = std::uint64_t;
#ifdef __cpp_lib_jthread
using WorkerThread = std::jthread;
#else
// 部分 Apple libc++ 尚无 jthread。探针只用到退出作用域时等待线程结束。
struct WorkerThread : std::thread {
    using std::thread::thread;
    WorkerThread(WorkerThread &&) noexcept = default;
    ~WorkerThread() {
        if (joinable()) join();
    }
};
#endif
Count peak_bytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    return GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters)
               ? counters.PeakWorkingSetSize
               : 0;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
#ifdef __APPLE__
    return usage.ru_maxrss;
#else
    return usage.ru_maxrss * 1024ULL;
#endif
#endif
}
// 仅开发驱动向标准输入写入清单。每行是一个地形任务，资源组合按资源量、开局、地脉排序。
struct Job {
    Count index{};
    std::int32_t seed{};
    Config cfg;
    int layers{};
};
Job parse(const std::string &line) {
    Job job;
    auto &c = job.cfg;
    std::istringstream in(line);
    int script;
    std::string extra;
    if (!(in >> job.index >> job.seed >> script >> c.size >> c.temperature >> c.world_age >> c.rainfall >>
          c.sea >> c.resources >> c.start >> c.ley >> job.layers) ||
        (in >> extra) || job.layers < 1 || job.layers > 18 || c.resources < 1 || c.resources > 3 ||
        c.start < 1 || c.start > 3 ||
        6 * (c.resources - 1) + 2 * (c.start - 1) + int(c.ley) + job.layers > 18)
        throw std::invalid_argument("测试清单格式或配置区间错误");
    c.script = map_info(static_cast<MapScript>(script)).script;
    return job;
}
void array(std::ostream &out, const auto &values) {
    out << '[';
    bool first = true;
    for (int x : values) {
        if (!first) out << ',';
        first = false;
        out << x;
    }
    out << ']';
}
void peak(std::ostream &out, const Peak &p) {
    if (p.value < 0) {
        out << "null";
        return;
    }
    out << '[' << p.value << ',' << p.ties;
    for (int i : p.pos) out << ',' << i;
    out << ']';
}
// 可选清单前缀只解析一次。标识关联不可变的采集列定义，不含排名、分母等视图选项。
struct Collection {
    std::string key;
    int wonder = 0;
    std::optional<cli::rules::Program> program;
    void read() {
        std::string line, extra, condition;
        std::getline(std::cin, line);
        std::istringstream header(line);
        int sites, water, count;
        if (!(header >> key >> sites >> wonder >> water >> count) || (header >> extra) ||
            key.size() != 64 || key.find_first_not_of("0123456789abcdef") != key.npos ||
            (sites != 0 && sites != 1) || (water != 0 && water != 1) || count < 1 || count > 16 ||
            (wonder && (sites || wonder < 6 || wonder > 45 || wonder_name(wonder).empty())) ||
            !std::getline(std::cin, condition))
            throw std::invalid_argument("统计采集头无效");
        std::vector<std::string> columns(count);
        for (auto &col : columns)
            if (!std::getline(std::cin, col)) throw std::invalid_argument("统计指标不完整");
        cli::Options options;
        options.water = water;
        options.wonder = wonder;
        program.emplace(options, sites != 0, condition, columns);
    }
    void write(std::ostream &out, const Map &m, const Engine &e, const Analyzer &analyzer) const {
        if (!program) return;
        cli::rules::Session session(*program, e, m);
        out << R"(,"custom":[")" << key << R"(",[)" << std::setprecision(17);
        bool first = true;
        auto add = [&](int tile) {
            if (!session.select_object(tile)) return;
            if (!first) out << ',';
            first = false;
            out << '[' << tile;
            for (int root : program->outputs) {
                out << ',';
                if (auto value = session.column(root)) out << *value;
                else out << "null";
            }
            out << ']';
        };
        if (program->sites) {
            for (int i = 0; i < m.count(); ++i)
                if (analyzer.cells[i].center) add(i);
        } else if (wonder) {
            if (auto w = m.find(wonder)) add(std::ranges::min(w->tiles()));
        } else add(-1);
        out << "]]";
    }
};
void row(std::ostream &out, Count seq, const Map &m, const Engine &e, const Geography &g, const Metrics &r,
         const Analyzer &analyzer, const Collection &plan) {
    out << "{\"seq\":" << seq << ",\"width\":" << m.width << (wraps_x(m.script) ? "" : ",\"wrapX\":false")
        << ",\"rng\":[" << m.state << ',' << m.calls.back() << ',' << m.resource_state << ','
        << m.resource_calls.back() << "],\"centers\":" << r.centers << ",\"triples\":" << r.triples
        << ",\"usable\":" << r.usable;
    out << ",\"wonders\":[";
    for (std::size_t i = 0; i < g.wonders.size(); ++i) {
        const auto &[id, tile, benefits] = g.wonders[i];
        if (i) out << ',';
        out << '[' << id << ',' << tile << ",[";
        bool first = true;
        for (const auto &[j, contacts, bonus] : benefits) {
            if (!first) out << ',';
            first = false;
            const char group = resource_group(m.resource[j]);
            const int resource = group == 'L' || group == 'B' ? m.resource[j] : -1;
            out << '[' << j << ',' << contacts << ',' << int(m.biome[j]) << ',' << int(m.elevation[j])
                << ',' << int(m.feature[j]) << ',' << resource << ',';
            array(out, analyzer.cells[j].visible);
            out << ',';
            array(out, bonus);
            out << ']';
        }
        const auto &local = r.by_wonder[i];
        out << "],{";
        if (!benefits.empty()) {
            out << "\"total\":";
            peak(out, local.total);
            out << ",\"food\":";
            peak(out, local.food);
            out << ",\"three\":";
            peak(out, local.three);
            out << ",\"wood\":";
            peak(out, local.wood);
        }
        out << "}]";
    }
    out << "],\"pairs\":[";
    for (std::size_t k = 0; k < g.pairs.size(); ++k) {
        if (k) out << ',';
        const auto &p = g.pairs[k];
        array(out, std::array{int(m.wonder[p[1]]), int(m.wonder[p[2]]), p[0], p[1], p[2]});
    }
    out << "],\"yields\":[";
    for (int b = Food; b <= Total; ++b) {
        if (b != Food) out << ',';
        const int i = r.best[b].pos[0];
        if (i < 0) {
            out << "null";
            continue;
        }
        const auto tile = e.tile_info(i);
        out << '[';
        array(out, tile.yields(m.resource[i], true));
        out << ',';
        array(out, tile.yields(m.resource[i]));
        out << ']';
    }
    out << "],\"best\":[";
    for (int b = 0; b < Boards; ++b) {
        if (b) out << ',';
        peak(out, r.best[b]);
    }
    out << "],\"near\":[";
    for (int b = 0; b < Boards; ++b) {
        if (b) out << ',';
        peak(out, r.nearby[b]);
    }
    out << "],\"joint\":[";
    int max_l = 36;
    while (max_l >= 0 && r.joint[max_l].value < 0) --max_l;
    for (int i = 0; i <= max_l; ++i) {
        if (i) out << ',';
        peak(out, r.joint[i]);
    }
    // 空对象表示已统计且没有陆地孤品；旧任务缺少整个字段，不能算成零。
    const auto &singles = r.singles;
    out << "],\"singles\":{";
    if (!singles.origins.empty()) {
        out << "\"origins\":[";
        for (std::size_t i = 0; i < singles.origins.size(); ++i) {
            if (i) out << ',';
            array(out, singles.origins[i]);
        }
        out << "],\"ring\":";
        peak(out, singles.ring);
        out << ",\"local\":";
        peak(out, singles.local);
        out << ",\"direct\":";
        peak(out, singles.direct);
        out << ",\"joint\":[";
        for (std::size_t i = 0; i <= singles.origins.size(); ++i) {
            if (i) out << ',';
            peak(out, singles.joint[i]);
        }
        out << ']';
    }
    out << "},\"hist\":[";
    for (int b = 0; b < Boards; ++b) {
        if (b) out << ',';
        array(out, r.counts[b]);
    }
    out << "],\"delta\":";
    array(out, r.reveal_delta);
    out << ",\"luxIds\":[";
    auto rings = e.neighborhoods();
    for (int b = BestThree; b <= Mix3; ++b) {
        if (b != BestThree) out << ',';
        int i = r.best[b].pos[0];
        if (i < 0) {
            out << "null";
            continue;
        }
        out << '[';
        bool first = true;
        for (int k = 0; k < 36; ++k) {
            int j = rings[i][k];
            if (j >= m.count() || !m.land[j] || resource_group(m.resource[j]) != 'L') continue;
            if (!first) out << ',';
            first = false;
            out << int(m.resource[j]);
        }
        out << ']';
    }
    out << ']';
    plan.write(out, m, e, analyzer);
    out << "}\n";
}
struct Stats {
    Count inputs{}, terrains{}, resources{}, centers{}, failures{}, checksum{};
    double waiting{}, writing{};
    void add(const Stats &s) {
        inputs += s.inputs;
        terrains += s.terrains;
        resources += s.resources;
        centers += s.centers;
        failures += s.failures;
        checksum += s.checksum;
    }
};
// 对照层 0～3 只回传计数，4 为完整计算与输出，不能用较低的层级代替主结果。
struct Worker {
    const Collection &plan;
    explicit Worker(const Collection &collection) : plan(collection) {}
    Analyzer analyzer;
    std::optional<Engine> engine;
    std::array<int, 6> prior{};
    void run(const Job &j, int stage, Stats &stats, std::ostream &out) {
        const Config &c = j.cfg;
        const std::array key{int(c.script), c.size, c.temperature, c.world_age, c.rainfall, c.sea};
        if (!engine || key != prior) {
            engine.emplace(c);
            prior = key;
        }
        auto &e = *engine;
        const auto &m = e.generate(j.seed);
        ++stats.terrains;
        stats.inputs += j.layers;
        stats.checksum += m.state;
        if (stage == 0) return;
        Geography geo;
        if (stage >= 2) geo = geography(e, m);
        int first = 6 * (c.resources - 1) + 2 * (c.start - 1) + int(c.ley);
        for (int k = 0; k < j.layers; ++k) {
            const int layer = first + k;
            e.populate(1 + layer / 6, 1 + layer / 2 % 3, layer % 2);
            ++stats.resources;
            stats.checksum += m.resource_state;
            if (stage < 2) continue;
            const auto state = m.resource_state;
            const auto calls = m.resource_calls;
            auto r = analyzer.analyze(e, m, geo, stage >= 3);
            stats.centers += r.centers;
            for (const auto &p : r.best) stats.checksum += p.value + 1;
            if (stage == 4) {
                try {
                    analyzer.verify(m, geo, r);
                    if (state != m.resource_state || calls != m.resource_calls)
                        throw std::logic_error("分析修改了随机数状态");
                    row(out, j.index + k, m, e, geo, r, analyzer, plan);
                } catch (const std::logic_error &err) {
                    ++stats.failures;
                    out << "{\"seq\":" << j.index + k << ",\"error\":\"" << err.what() << "\"}\n";
                }
            }
        }
    }
};
void process(int threads, int block, int stage, bool custom) {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Collection plan;
    if (custom) plan.read();
    std::mutex input, output;
    std::condition_variable cv;
    Count taken = 0, written = 0;
    Stats total;
    std::exception_ptr error;
    auto worker = [&] {
        try {
            Worker local(plan);
            for (;;) {
                Count order;
                std::vector<Job> jobs;
                {
                    std::lock_guard lock(input);
                    std::string line;
                    while (int(jobs.size()) < block && std::getline(std::cin, line))
                        jobs.push_back(parse(line));
                    if (jobs.empty()) return;
                    order = taken++;
                }
                std::ostringstream out;
                Stats stats;
                for (const auto &j : jobs) local.run(j, stage, stats, out);
                // 每个线程最多持有一个已算完的块，消费端变慢时由管道反压。
                auto begin = Clock::now();
                std::unique_lock lock(output);
                cv.wait(lock, [&] { return error || order == written; });
                if (error) return;
                auto emit = Clock::now();
                total.waiting += std::chrono::duration<double>(emit - begin).count();
                total.add(stats);
#ifdef __APPLE__
                if (stage == 4) std::cout << out.str();
#else
                if (stage == 4) std::cout << out.view();
#endif
                if (!std::cout) throw std::runtime_error("测试输出失败");
                total.writing += std::chrono::duration<double>(Clock::now() - emit).count();
                ++written;
                lock.unlock();
                cv.notify_all();
            }
        } catch (...) {
            std::lock_guard lock(output);
            if (!error) error = std::current_exception();
            cv.notify_all();
        }
    };
    {
        std::vector<WorkerThread> pool;
        for (int i = 0; i < threads; ++i) pool.emplace_back(worker);
    }
    if (error) std::rethrow_exception(error);
    if (!total.inputs) throw std::invalid_argument("测试输入为空");
    std::cout << "{\"inputs\":" << total.inputs << ",\"terrains\":" << total.terrains
              << ",\"resources\":" << total.resources << ",\"centers\":" << total.centers
              << ",\"failures\":" << total.failures << ",\"checksum\":" << total.checksum
              << ",\"workerWait\":" << total.waiting << ",\"writeSeconds\":" << total.writing
              << ",\"peakBytes\":" << peak_bytes() << "}\n";
}
} // 匿名命名空间
int main(int argc, char **argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--scripts") {
            for (const auto &map : map_scripts())
                std::cout << int(map.script) << ' ' << map.key << ' ' << map.name << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--boards") {
            std::cout << Boards << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--singletons") {
            std::cout << "1\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-metrics") {
            Collection{}.read();
            return 0;
        }
        const bool custom = argc == 5 && std::string_view(argv[4]) == "--metrics";
        if (argc != 4 && !custom)
            throw std::invalid_argument(
                "开发内部探针需要线程数、块大小和对照层级，请使用 tools/discovery.py");
        int threads = std::stoi(argv[1]), block = std::stoi(argv[2]), stage = std::stoi(argv[3]);
        if (threads < 1 || threads > 128 || block < 1 || block > 256 || stage < 0 || stage > 4)
            throw std::invalid_argument("开发探针参数越界");
        process(threads, block, stage, custom);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
