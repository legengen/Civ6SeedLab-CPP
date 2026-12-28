#include "discovery.hpp"
#include "options.hpp"
#include "rules.hpp"
#include "statistics.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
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
#include <fcntl.h>
#include <io.h>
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
    for (auto x : values) {
        if (!first) out << ',';
        first = false;
        out << +x; // 字节输出为数字，32 位无符号随机状态不得转为负数。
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
    // 可选事实缓存由方案指定，绝不隐式开启旧版排行榜。
    enum Cache { centers = 1, singles = 2, pairs = 4, benefits = 8 };
    int facts = 0;
    std::optional<cli::rules::Program> program;
    std::optional<cli::rules::OpeningSpec> opening;
    void read() {
        std::string line, extra, condition;
        std::getline(std::cin, line);
        std::istringstream header(line);
        int sites, water, count;
        if (!(header >> key >> sites >> wonder >> water >> count) ||
            (!(header >> std::ws).eof() && (!(header >> facts) || (header >> extra))) || key.size() != 64 ||
            key.find_first_not_of("0123456789abcdef") != key.npos || (sites < 0 || sites > 2) ||
            (water != 0 && water != 1) || count < 0 || count > stats::MaxColumns ||
            facts < 0 || facts > 15 ||
            (!count && (sites || wonder)) ||
            (wonder && (sites || wonder < 6 || wonder > 45 || wonder_name(wonder).empty())) ||
            !std::getline(std::cin, condition))
            throw std::invalid_argument("统计采集头无效");
        if (!count) return;
        if (sites == 2) opening = cli::rules::OpeningSpec::read(std::cin);
        std::vector<std::string> columns(count);
        for (auto &col : columns)
            if (!std::getline(std::cin, col)) throw std::invalid_argument("统计指标不完整");
        cli::Options options;
        options.water = water;
        options.wonder = wonder;
        if (opening) options.start = opening->start;
        program.emplace(options, sites == 1, condition, columns, opening ? &*opening : nullptr);
    }
    bool needs_resources() const {
        // 绿洲、地热和水体重算在 populate 内；只对地形阶段已经稳定的属性提前返回。
        if (facts & (centers | singles | benefits)) return true;
        if (!program) return false;
        using namespace cli::rules;
        if (opening || program->sites ||
            std::ranges::any_of(program->fields, [](const Field &f) { return f.stage != Stage::terrain; }))
            return true;
        return std::ranges::any_of(program->properties, [](const Property &p) {
            using enum Attribute;
            switch (p.type) {
            case x:
            case y:
            case land:
            case hill:
            case trees:
            case wooded_hill:
                return false;
            case biome:
                return p.arg == 1;
            case feature:
                return p.arg == 0 || p.arg >= 8;
            default:
                return true;
            }
        });
    }
    bool skip(const Map &m, const Engine &e) const {
        if (facts || !program || program->sites) return false;
        if (wonder && !m.find(wonder)) return true;
        // 只有确定为假才淘汰，依赖资源的条件在这里仍为待定。
        return !cli::rules::Session(*program, e, m).permits(cli::rules::Stage::terrain);
    }
    // 明细和原生归约共用相同的对象游标、谓词和列顺序。
    int visit(const Map &m, const Engine &e, bool skipped, auto emit) const {
        if (skipped) return 0;
        cli::rules::Session session(*program, e, m);
        if (opening) {
            if (!session.permits(cli::rules::Stage::natural)) return 0;
            const auto start = e.predict_prepared(opening->start);
            if (session.select_opening(start)) emit(start.player(), session, &start);
            return 0;
        }
        auto add = [&](int tile) {
            if (session.select_object(tile)) emit(tile, session, nullptr);
        };
        int count = 0;
        if (program->sites) {
            for (int i = 0; i < m.count(); ++i)
                if (m.can_settle(i)) {
                    ++count;
                    add(i);
                }
        } else if (wonder) {
            if (auto w = m.find(wonder)) add(std::ranges::min(w->tiles()));
        } else
            add(-1);
        return count;
    }
    void write(std::ostream &out, const Map &m, const Engine &e, bool skipped) const {
        if (!program) return;
        out << R"(,"custom":[")" << key << R"(",[)" << std::setprecision(17);
        bool first = true;
        std::optional<std::array<std::uint32_t, 4>> proof;
        const int count =
            visit(m, e, skipped, [&](int tile, cli::rules::Session &session, const StartResult *start) {
                if (start) proof = opening->reference(*start);
                if (!first) out << ',';
                first = false;
                out << '[' << tile;
                for (int root : program->outputs) {
                    out << ',';
                    // 计数和产出通常是小整数，避免逐格调用通用浮点格式化。
                    const auto value = session.column(root);
                    if (!value)
                        out << "null";
                    else if (std::abs(*value) < 0x1p31 && int(*value) == *value)
                        out << int(*value);
                    else
                        out << *value;
                }
                out << ']';
            });
        out << "]]";
        if (proof) {
            out << R"(,"startRef":)";
            array(out, *proof);
        }
        if (program->sites) out << ",\"centers\":" << count;
    }
};
void write_benefits(std::ostream &out, const Map &m, const Engine &e, const WonderInfo &w,
                    const Analyzer *analyzer = nullptr) {
    const auto &benefits = w.benefits;
    bool first = true;
    for (const auto &[j, contacts, bonus] : benefits) {
        if (!first) out << ',';
        first = false;
        const char group = resource_group(m.resource[j]);
        const int resource = group == 'L' || group == 'B' ? m.resource[j] : -1;
        out << '[' << j << ',' << contacts << ',' << int(m.biome[j]) << ',' << int(m.elevation[j]) << ','
            << int(m.feature[j]) << ',' << resource << ',';
        array(out, analyzer ? analyzer->cells[j].visible : e.tile_info(j).yields(m.resource[j], true));
        out << ',';
        array(out, bonus);
        out << ']';
    }
}
void reference(std::ostream &out, const Map &m) {
    out << R"("width":)" << m.width << R"(,"rng":[)" << m.state << ',' << m.calls.back();
    if (!m.resource.empty()) out << ',' << m.resource_state << ',' << m.resource_calls.back();
    out << "],\"wonderOrigins\":[";
    bool first = true;
    for (const auto &w : m.wonders) {
        if (!first) out << ',';
        first = false;
        out << '[' << w.id << ',' << std::ranges::min(w.tiles()) << ']';
    }
    out << ']';
}
void reduce_row(stats::Rows &rows, Count seq, const Map &m, const Engine &e, const Collection &plan,
                bool skipped, const stats::Program &program) {
    rows.seq = seq;
    rows.samples.clear();
    std::optional<std::array<std::uint32_t, 4>> proof;
    if (!plan.program) {
        program.collect(rows, m, e);
    } else {
        plan.visit(m, e, skipped, [&](int tile, cli::rules::Session &session, const StartResult *start) {
            if (start && program.needs_ref) proof = plan.opening->reference(*start);
            auto &sample = rows.samples.emplace_back(stats::Sample{tile, plan.wonder});
            int i = 0;
            for (int root : plan.program->outputs)
                sample.values[i++] = session.column(root).value_or(stats::missing);
        });
    }
    if (program.needs_ref) {
        std::ostringstream ref;
        ref << '{';
        reference(ref, m);
        if (proof) {
            ref << R"(,"startRef":)";
            array(ref, *proof);
        }
        ref << '}';
        rows.ref = ref.str();
    }
}
// 只保留重建校验信息以及程序要求的事实。固定榜、直方图和孤品空间分析不在这条路径上。
void program_row(std::ostream &out, Count seq, const Map &m, const Engine &e, const Collection &plan,
                 bool skipped) {
    out << R"({"seq":)" << seq << ',';
    reference(out, m);
    bool first;
    if ((plan.facts & Collection::centers) && !(plan.program && plan.program->sites)) {
        int n = 0;
        for (int i = 0; i < m.count(); ++i) n += m.can_settle(i);
        out << ",\"centers\":" << n;
    }
    if (plan.facts & Collection::singles) {
        out << R"(,"singles":{"origins":[)";
        first = true;
        for (const auto &item : singleton_origins(m)) {
            if (!first) out << ',';
            first = false;
            array(out, item);
        }
        out << "]}";
    }
    if (plan.facts & (Collection::pairs | Collection::benefits)) {
        auto g = geography(e, m, plan.facts & Collection::pairs, plan.facts & Collection::benefits);
        if (plan.facts & Collection::pairs) {
            out << ",\"pairs\":[";
            first = true;
            for (const auto &p : g.pairs) {
                if (!first) out << ',';
                first = false;
                array(out, std::array{int(m.wonder[p[1]]), int(m.wonder[p[2]]), p[0], p[1], p[2]});
            }
            out << ']';
        }
        if (plan.facts & Collection::benefits) {
            out << ",\"wonders\":[";
            first = true;
            for (const auto &w : g.wonders) {
                if (!first) out << ',';
                first = false;
                out << '[' << w.id << ',' << w.tile << ",[";
                write_benefits(out, m, e, w);
                out << "],{}]";
            }
            out << ']';
        }
    }
    plan.write(out, m, e, skipped);
    out << "}\n";
}
void row(std::ostream &out, Count seq, const Map &m, const Engine &e, const Geography &g, const Metrics &r,
         const Analyzer &analyzer) {
    out << "{\"seq\":" << seq << ",\"width\":" << m.width << (wraps_x(m.script) ? "" : ",\"wrapX\":false")
        << ",\"rng\":[" << m.state << ',' << m.calls.back() << ',' << m.resource_state << ','
        << m.resource_calls.back() << "],\"centers\":" << r.centers << ",\"triples\":" << r.triples
        << ",\"usable\":" << r.usable;
    out << ",\"wonders\":[";
    for (std::size_t i = 0; i < g.wonders.size(); ++i) {
        const auto &[id, tile, benefits] = g.wonders[i];
        if (i) out << ',';
        out << '[' << id << ',' << tile << ",[";
        write_benefits(out, m, e, g.wonders[i], &analyzer);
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
    void run(const Job &j, int stage, Stats &stats, std::ostream &out, const stats::Program *reduction,
             stats::Rows *rows) {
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
        if (!plan.key.empty()) {
            const bool skipped = plan.skip(m, e);
            const bool populate = !skipped && plan.needs_resources();
            for (int k = 0; k < j.layers; ++k) {
                if (populate) {
                    const int layer = 6 * (c.resources - 1) + 2 * (c.start - 1) + int(c.ley) + k;
                    e.populate(1 + layer / 6, 1 + layer / 2 % 3, layer % 2);
                    ++stats.resources;
                    stats.checksum += m.resource_state;
                }
                if (reduction)
                    reduce_row(*rows, j.index, m, e, plan, skipped, *reduction);
                else
                    program_row(out, j.index + k, m, e, plan, skipped);
            }
            return;
        }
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
                    row(out, j.index + k, m, e, geo, r, analyzer);
                } catch (const std::logic_error &err) {
                    ++stats.failures;
                    out << "{\"seq\":" << j.index + k << ",\"error\":\"" << err.what() << "\"}\n";
                }
            }
        }
    }
};
void process(int threads, int block, int stage, bool custom, bool reduce) {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Collection plan;
    if (custom) plan.read();
    std::optional<stats::Program> reduction;
    std::optional<stats::Reducer> ordered;
    if (reduce) {
        reduction.emplace(std::cin, plan.program ? int(plan.program->outputs.size()) : 0, plan.facts);
        // 小块独立并行归约。大块仍分给多个生成线程；显式命中只维护一份明细，
        // 避免多线程同时缓存多份大结果。按顺序处理整图，达到上限后不纳入任何预读图。
        if (reduction->saves_hits || reduction->batch > 8) {
            ordered.emplace(*reduction);
            if (reduction->remaining || (plan.program && plan.program->sites)) block = 1;
        } else
            block = reduction->batch;
    }
    bool stopped = false;
    std::mutex input, output;
    std::condition_variable cv;
    Count taken = 0, written = 0;
    Stats total;
    std::exception_ptr error;
    auto worker = [&] {
        try {
            Worker local(plan);
            std::optional<stats::Reducer> parallel;
            if (reduce && !ordered) parallel.emplace(*reduction);
            std::vector<stats::Rows> rows(reduce ? (parallel ? 1 : block) : 0);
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
                for (std::size_t i = 0; i < jobs.size(); ++i) {
                    if (reduce && jobs[i].layers != 1)
                        throw std::invalid_argument("原生归约每行需要一张地图");
                    auto target = reduce ? &rows[parallel ? 0 : i] : nullptr;
                    local.run(jobs[i], stage, stats, out, reduce ? &*reduction : nullptr, target);
                    if (parallel) parallel->append(out, *target);
                }
                if (parallel) parallel->flush(out);
                // 每个线程最多持有一个已算完的块，消费端变慢时由管道反压。
                auto begin = Clock::now();
                std::unique_lock lock(output);
                cv.wait(lock, [&] { return error || stopped || order == written; });
                if (error || stopped) return;
                auto emit = Clock::now();
                total.waiting += std::chrono::duration<double>(emit - begin).count();
                total.add(stats);
                if (ordered)
                    for (std::size_t i = 0; i < jobs.size(); ++i) {
                        if (ordered->append(out, rows[i])) {
                            stopped = true;
                            break;
                        }
                    }
#ifdef __APPLE__
                if (stage == 4) std::cout << out.str();
#else
                if (stage == 4) std::cout << out.view();
#endif
                // 纯概率块可能只有百余字节，不能等管道缓冲区凑满才显示进度或响应暂停。
                if (reduce && out.tellp() > 0) std::cout.flush();
                if (!std::cout) throw std::runtime_error("测试输出失败");
                total.writing += std::chrono::duration<double>(Clock::now() - emit).count();
                if (stopped) {
                    cv.notify_all();
                    return;
                }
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
    if (ordered) ordered->flush(std::cout);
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
        if (argc == 2 && std::string_view(argv[1]) == "--reduce-rows") {
#ifdef _WIN32
            _setmode(_fileno(stdin), _O_BINARY);
#endif
            std::ios::sync_with_stdio(false);
            std::cin.tie(nullptr);
            stats::replay(std::cin, std::cout);
            return 0;
        }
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
            Collection plan;
            plan.read();
            std::cout << (plan.opening ? "start" : plan.needs_resources() ? "natural" : "terrain") << '\n';
            return 0;
        }
        const bool reduce = argc == 5 && std::string_view(argv[4]) == "--reduce";
        const bool custom = reduce || (argc == 5 && std::string_view(argv[4]) == "--metrics");
        if (argc != 4 && !custom)
            throw std::invalid_argument(
                "开发内部探针需要线程数、块大小和对照层级，请使用 tools/discovery.py");
        int threads = std::stoi(argv[1]), block = std::stoi(argv[2]), stage = std::stoi(argv[3]);
        if ((custom && stage != 4) || threads < 1 || threads > 128 || block < 1 || block > 256 ||
            stage < 0 || stage > 4)
            throw std::invalid_argument("开发探针参数越界");
        process(threads, block, stage, custom, reduce);
        return 0;
    } catch (const stats::ReferenceRequired &) {
        // 输出只在整块上提交。驱动从最后确认位置改用 Python 精确整数，不重复累加。
        std::cout << R"({"reference":true})" << '\n';
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
