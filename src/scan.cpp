#include "cli.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>

namespace seedlab::cli {
namespace {
using Clock = std::chrono::steady_clock;
using Count = std::uint64_t;
std::atomic_bool interrupted{false};
static_assert(std::atomic_bool::is_always_lock_free);
void stop(int) {
    interrupted.store(true, std::memory_order_relaxed);
}
struct Goods {
    int total = 0, lux = 0, horses = 0;
    std::array<int, 55> counts{};
    std::string text() const {
        std::ostringstream out;
        for (int id = 0; id < int(counts.size()); ++id)
            if (counts[id]) out << resource_name(id) << "×" << counts[id] << ' ';
        auto s = out.str();
        if (!s.empty()) s.pop_back();
        return s;
    }
};
int distance(const Map &m, int tile, const Wonder &w) {
    int d = m.count();
    for (int j : w.tiles()) d = std::min(d, m.distance(tile, j));
    return d;
}
Goods measure(const Map &m, const Wonder &w, const Options &o) {
    Goods result;
    // 遍历资源格而非分别遍历多格奇观的各个环，交叠区域只计一次。
    for (int i = 0; i < m.count(); ++i) {
        int id = m.resource[i];
        if (id < 0 || id == 54 || m.wonder[i]) continue;
        if (!m.land[i]) {
            if (!o.water) continue;
        } else if (m.elevation[i] == 2 || m.feature[i] == 1 || m.feature[i] == 3)
            continue;
        int d = distance(m, i, w);
        if (d < o.from || d > o.radius) continue;
        ++result.total;
        result.lux += resource_group(id) == 'L';
        result.horses += id == 42;
        ++result.counts[id];
    }
    return result;
}
std::string locations(const Map &m, const Wonder &w) {
    std::ostringstream out;
    for (int j : w.tiles()) out << '(' << j % m.width << ',' << j / m.width << ')';
    return out.str();
}
void header(std::ostream &out, const Options &o) {
    out << "地图种子,主奇观编号,主奇观,主奇观占格,一环陆地,丘陵,树林,雨林,带树丘陵,第二奇观编号,"
           "第二奇观占格,最短间距,尺寸,气温,世界年龄,降雨,海平面";
    if (o.goods) out << ",资源量,开局,地脉,计水上,起始环,结束环,资源总数,奢侈数,马数,资源明细";
    out << '\n';
}
bool search(Engine &engine, const Map &m, std::int32_t seed, const Options &o, std::ostream &out) {
    const Wonder *w = m.find(o.wonder);
    if (!w) return false;
    const auto r = engine.rim(*w);
    if (r.hills < o.hills || r.forest() < o.forest || r.wood_hills < o.both) return false;
    const Wonder *second = o.second ? m.find(o.second) : nullptr;
    int gap = m.count();
    if (o.second) {
        if (!second) return false;
        for (int i : second->tiles()) gap = std::min(gap, distance(m, i, *w));
        if (o.max_gap && gap > o.max_gap) return false;
    }
    Goods g;
    if (o.goods) {
        g = measure(engine.populate(), *w, o);
        if (g.lux < o.lux || g.horses < o.horses || g.total < o.minimum ||
            (o.resource >= 0 && g.counts[o.resource] < o.required))
            return false;
    }
    const Config &c = o.config;
    out << seed << ',' << w->id << ',' << wonder_name(w->id) << ",\"" << locations(m, *w) << "\"," << r.land
        << ',' << r.hills << ',' << r.woods << ',' << r.rainforest << ',' << r.wood_hills << ',';
    if (second)
        out << second->id << ",\"" << locations(m, *second) << "\"," << gap;
    else
        out << ",,";
    out << ',' << c.size << ',' << c.temperature << ',' << c.world_age << ',' << c.rainfall << ',' << c.sea;
    if (o.goods)
        out << ',' << c.resources << ',' << c.start << ',' << c.ley << ',' << o.water << ',' << o.from
            << ',' << o.radius << ',' << g.total << ',' << g.lux << ',' << g.horses << ',' << g.text();
    out << '\n';
    return true;
}
} // 匿名命名空间
void inspect(const Options &o) {
    Engine engine(o.config);
    const Map &m = engine.generate(o.first);
    if (o.goods) engine.populate();
    const auto &c = o.config;
    std::cout << "地图种子 " << o.first << "  千湖 " << m.width << "×" << m.height << "  气温 "
              << c.temperature << "  世界年龄 " << c.world_age << "  降雨 " << c.rainfall << "  海平面 "
              << c.sea << '\n';
    std::cout << "自然奇观 " << m.wonders.size() << " 座，坐标从 0 开始，按实际占格列出。\n";
    if (o.goods)
        std::cout << "天然资源 " << o.from << "–" << o.radius << " 环，"
                  << (o.water ? "含水上" : "只计陆地") << "，资源量 " << c.resources << "，开局 " << c.start
                  << "，地脉 " << c.ley << '\n';
    if (o.wonder && !m.find(o.wonder)) std::cout << "未生成" << wonder_name(o.wonder) << '\n';
    for (const auto &w : m.wonders) {
        if (o.wonder && o.wonder != w.id) continue;
        Rim r = engine.rim(w);
        std::cout << w.id << ' ' << wonder_name(w.id) << ' ' << locations(m, w) << "  陆地 " << r.land
                  << " 丘陵 " << r.hills << " 树林 " << r.woods << " 雨林 " << r.rainforest << " 带树丘陵 "
                  << r.wood_hills << '\n';
        if (o.goods) {
            const auto g = measure(m, w, o);
            std::cout << "  资源 " << g.total << " 奢侈 " << g.lux << " 马 " << g.horses << "  " << g.text()
                      << '\n';
        }
    }
    std::cout << "奇观阶段随机数调用 " << m.calls.back() << "，状态 " << m.state << '\n';
    if (o.goods)
        std::cout << "资源阶段累计调用 " << m.resource_calls.back() << "，状态 " << m.resource_state
                  << '\n';
}
int batch(const Options &o) {
    std::ofstream csv;
    if (!o.csv.empty()) {
        if (std::filesystem::exists(o.csv)) throw std::runtime_error("结果文件已存在，请换一个文件名");
        csv.open(o.csv, std::ios::binary);
        if (!csv) throw std::runtime_error("无法创建结果文件");
        csv << "\xef\xbb\xbf";
    }
    std::ostream &out = csv.is_open() ? csv : std::cout;
    if (!o.benchmark) header(out, o);
    std::vector<Engine> engines;
    engines.reserve(o.threads);
    for (unsigned i = 0; i < o.threads; ++i) {
        auto &e = engines.emplace_back(o.config);
        for (unsigned k = 0; k < o.warmup; ++k) {
            e.generate(-1 - int(k));
            if (o.goods) e.populate();
        }
    }
    std::signal(SIGINT, stop);
    std::atomic<Count> next{0};
    const Count block = std::clamp<Count>(o.count / (4 * o.threads), 1, 16);
    Count completed = 0, hits = 0;
    std::uint32_t checksum = 0;
    std::exception_ptr error;
    std::mutex gate;
    std::condition_variable ready;
    auto last = Clock::now();
    const auto begin = last;
    auto worker = [&](Engine &e) {
        try {
            while (!interrupted.load(std::memory_order_relaxed)) {
                const Count from = next.fetch_add(block, std::memory_order_relaxed);
                if (from >= o.count) break;
                const Count end = std::min(from + block, o.count);
                std::ostringstream rows;
                std::uint32_t sum = 0;
                Count found = 0;
                for (Count j = from; j < end; ++j) {
                    auto seed = o.seed(j);
                    const auto &m = e.generate(seed);
                    if (o.benchmark) {
                        if (o.goods) e.populate();
                        sum += o.goods ? m.resource_state : m.state;
                        found += m.wonders.size();
                    } else
                        found += search(e, m, seed, o, rows);
                }
                // 工作线程各自只暂存一块。按输入顺序写出，基准测试仅求和，无需等待前一块。
                std::unique_lock lock(gate);
                if (!o.benchmark) ready.wait(lock, [&] { return error || completed == from; });
                if (error) return;
                hits += found;
                checksum += sum;
                if (!o.benchmark && found) {
                    out << rows.view();
                    out.flush();
                    if (!out) throw std::runtime_error("写入结果失败");
                }
                completed += end - from;
                auto now = Clock::now();
                if (!o.benchmark && now - last >= std::chrono::seconds(2)) {
                    std::cerr << "已扫描 " << completed << '/' << o.count << "，命中 " << hits << "，"
                              << int(completed / std::chrono::duration<double>(now - begin).count())
                              << " 张/秒\n";
                    last = now;
                }
                lock.unlock();
                if (!o.benchmark) ready.notify_all();
            }
        } catch (...) {
            std::lock_guard lock(gate);
            if (!error) error = std::current_exception();
            interrupted.store(true);
            ready.notify_all();
        }
    };
    {
        std::vector<std::jthread> pool;
        try {
            for (auto &e : engines) pool.emplace_back(worker, std::ref(e));
        } catch (...) {
            interrupted.store(true);
            throw;
        }
    }
    if (error) std::rethrow_exception(error);
    const double seconds = std::chrono::duration<double>(Clock::now() - begin).count();
    if (o.benchmark)
        std::cout << std::setprecision(10) << "{\"count\":" << completed << ",\"threads\":" << o.threads
                  << ",\"seconds\":" << seconds << ",\"rate\":" << completed / seconds
                  << ",\"wonders\":" << hits << ",\"checksum\":" << checksum << "}\n";
    else
        std::cerr << (completed == o.count ? "完成" : "已中止") << "，扫描 " << completed << '/' << o.count
                  << "，命中 " << hits << "，" << std::fixed << std::setprecision(1) << completed / seconds
                  << " 张/秒\n";
    out.flush();
    if (!out) throw std::runtime_error("写入结果失败");
    return completed == o.count ? 0 : 130;
}
} // 命名空间 seedlab::cli
