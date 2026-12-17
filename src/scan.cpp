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
    std::array<int, 55> counts{}, added{};
    bool passes(const Options &o) const {
        return lux >= o.lux && horses >= o.horses && total >= o.minimum &&
               (o.resource < 0 || counts[o.resource] >= o.required);
    }
    std::string text() const {
        std::ostringstream out;
        for (int id = 0; id < int(counts.size()); ++id) {
            if (counts[id] > added[id]) out << resource_name(id) << "×" << counts[id] - added[id] << ' ';
            if (added[id]) out << resource_name(id) << "*×" << added[id] << ' ';
        }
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
int nearest_city(const Map &m, const Wonder &w, const StartResult &s) {
    int d = m.count();
    for (int i : s.minor_starts) d = std::min(d, distance(m, i, w));
    return d;
}
bool fallback(const StartResult &s, int i) {
    return std::find(s.major_fallback.begin(), s.major_fallback.end(), i) != s.major_fallback.end();
}
Goods measure(const Map &m, const Wonder *w, const Options &o, const StartResult &s) {
    Goods result;
    const auto &layer = s.estimated_resource.empty() ? m.resource : s.estimated_resource;
    // 遍历资源格而非分别遍历多格奇观的各个环，交叠区域只计一次。
    for (int i = 0; i < m.count(); ++i) {
        int id = layer[i];
        if (id < 0 || id == 54 || m.wonder[i]) continue;
        if (o.natural && id != m.resource[i]) continue;
        if (!m.land[i]) {
            if (!o.water) continue;
        } else if (m.elevation[i] == 2 || m.feature[i] == 1 || m.feature[i] == 3)
            continue;
        int d = w ? distance(m, i, *w) : m.distance(i, s.player());
        if (d < o.from || d > o.radius) continue;
        ++result.total;
        result.lux += resource_group(id) == 'L';
        result.horses += id == 42;
        ++result.counts[id];
        result.added[id] += id != m.resource[i];
    }
    return result;
}
std::string xy(const Map &m, int i) {
    return "(" + std::to_string(i % m.width) + "," + std::to_string(i / m.width) + ")";
}
std::string locations(const Map &m, const Wonder &w) {
    std::ostringstream out;
    for (int j : w.tiles()) out << xy(m, j);
    return out.str();
}
void header(std::ostream &out, const Options &o) {
    out << "地图种子,主奇观编号,主奇观,主奇观占格,一环陆地,丘陵,树林,雨林,带树丘陵,第二奇观编号,"
           "第二奇观占格,最短间距,尺寸,气温,世界年龄,降雨,海平面,地图类型";
    if (o.goods) out << ",资源量,开局,地脉,计水上,起始环,结束环,资源总数,奢侈数,马数,资源明细";
    if (o.with_starts())
        out << ",游戏种子,领袖键,文明,领袖,随机AI,城邦数,出生X,出生Y,距主奇观,距第二奇观,主奇观距最近城邦,"
               "玩家回退,同分格数,海洋席位,资源中心,仅天然";
    out << '\n';
}
struct Match {
    StartResult starts;
    Goods goods;
    int ai{}, first{}, second{}, city{};
};
bool match_start(Engine &engine, const Map &m, const Options &o, const Wonder *w, const Wonder *second,
                 Match &best) {
    StartConfig config = o.start;
    for (int delta : {0, -1, 1, -2, 2}) {
        if (delta && !o.flex) break;
        config.ai = o.start.ai + delta;
        if (config.ai < 1 || config.ai > 19) continue;
        auto s = engine.predict_starts(config);
        int player = s.player();
        if (player < 0 || int(s.minor_starts.size()) != config.minors) continue;
        int d1 = w ? distance(m, player, *w) : 0, d2 = second ? distance(m, player, *second) : 0;
        if ((o.max_distance >= 0 && d1 > o.max_distance) ||
            (o.second_distance >= 0 && d2 > o.second_distance))
            continue;
        if (best.ai && std::pair(d1, d2) >= std::pair(best.first, best.second)) continue;
        int city = w ? nearest_city(m, *w, s) : m.count();
        if (city < o.min_city_gap) continue;
        auto goods = measure(m, o.around_start ? nullptr : w, o, s);
        if (!goods.passes(o)) continue;
        best = {std::move(s), goods, config.ai, d1, d2, city};
        if (!w || (!second && d1 == 1)) break;
    }
    return best.ai != 0;
}
bool search(Engine &engine, const Map &m, std::int32_t seed, const Options &o, std::ostream &out) {
    const Wonder *w = o.wonder ? m.find(o.wonder) : nullptr;
    if (o.wonder && !w) return false;
    const auto r = w ? engine.rim(*w) : Rim{};
    if (r.hills < o.hills || r.forest() < o.forest || r.wood_hills < o.both) return false;
    const Wonder *second = o.second ? m.find(o.second) : nullptr;
    int gap = m.count();
    if (o.second) {
        if (!second) return false;
        for (int i : second->tiles()) gap = std::min(gap, distance(m, i, *w));
        if (o.max_gap && gap > o.max_gap) return false;
    }
    // 地形限制与领袖无关，先淘汰未命中的地图，再生成资源并分配席位。
    Match match;
    auto &g = match.goods;
    if (o.with_starts()) {
        if (!match_start(engine, m, o, w, second, match)) return false;
    } else if (o.goods) {
        g = measure(engine.populate(), w, o, match.starts);
        if (!g.passes(o)) return false;
    }
    const Config &c = o.config;
    out << seed << ',';
    if (w)
        out << w->id << ',' << wonder_name(w->id) << ",\"" << locations(m, *w) << "\"," << r.land << ','
            << r.hills << ',' << r.woods << ',' << r.rainforest << ',' << r.wood_hills << ',';
    else
        out << ",,,,,,,,";
    if (second)
        out << second->id << ",\"" << locations(m, *second) << "\"," << gap;
    else
        out << ",,";
    out << ',' << c.size << ',' << c.temperature << ',' << c.world_age << ',' << c.rainfall << ',' << c.sea
        << ',' << map_info(c.script).name;
    if (o.goods)
        out << ',' << c.resources << ',' << c.start << ',' << c.ley << ',' << o.water << ',' << o.from
            << ',' << o.radius << ',' << g.total << ',' << g.lux << ',' << g.horses << ',' << g.text();
    if (o.with_starts()) {
        const auto &s = match.starts;
        const auto &l = s.leaders.front();
        int player = s.player();
        // 回放要保留玩家的选择方式，否则随机玩家会被当成固定领袖，后续 AI 名单随之改变。
        out << ',' << o.start.game_seed << ',' << (o.start.leader == "RANDOM" ? "RANDOM" : l.key)
            << ',' << l.civilization_name << ',' << l.name
            << ',' << match.ai << ',' << s.minor_starts.size() << ',' << player % m.width << ','
            << player / m.width << ',';
        if (w) out << match.first;
        out << ',';
        if (second) out << match.second;
        out << ',';
        if (match.city < m.count()) out << match.city;
        out << ',' << fallback(s, player) << ',' << s.player_ties << ',' << (s.ocean_start >= 0) << ','
            << (o.around_start ? "出生点" : "主奇观") << ',' << o.natural;
    }
    out << '\n';
    return true;
}
void print_goods(const Goods &g) {
    std::cout << "资源 " << g.total << " 奢侈 " << g.lux << " 马 " << g.horses << "  " << g.text() << '\n';
}
void print_starts(const Map &m, const Options &o, const StartResult &s) {
    int player = s.player();
    if (player < 0) throw std::runtime_error("陆地起点不足，无法分配完整席位。请调整人数或种子");
    const auto &l = s.leaders.front();
    std::cout << "游戏种子 " << o.start.game_seed << (o.start.leader == "RANDOM" ? "  玩家随机  " : "  ")
              << l.civilization_name << " / " << l.name
              << "  随机 AI " << o.start.ai << "  城邦 " << s.minor_starts.size() << '/' << o.start.minors
              << '\n';
    std::cout << "玩家预测出生 " << xy(m, player);
    if (s.ocean_start == player)
        std::cout << "  海洋出生";
    else if (fallback(s, player))
        std::cout << "  使用回退格，建议实机复核";
    else {
        std::cout << "  同分候选 " << s.player_ties;
        if (s.player_ties > 1) std::cout << "，实机位置可能偏移";
    }
    std::cout << "\n  出生点";
    print_goods(measure(m, nullptr, o, s));
    std::cout << "文明席位（首位为玩家）\n";
    for (std::size_t i = 0; i < s.seats.size(); ++i) {
        int j = s.seats[i];
        std::cout << "  " << i + 1 << ' ' << s.leaders[i].name << ' ' << xy(m, j);
        if (j == s.ocean_start) std::cout << " 海洋";
        if (fallback(s, j)) std::cout << " 回退";
        std::cout << '\n';
    }
    std::cout << "城邦位置";
    for (int j : s.minor_starts) {
        std::cout << ' ' << xy(m, j);
        if (std::find(s.minor_fallback.begin(), s.minor_fallback.end(), j) != s.minor_fallback.end())
            std::cout << "回退";
    }
    std::cout << '\n';
    if (int(s.minor_starts.size()) != o.start.minors)
        std::cout << "城邦未全部分配，批量筛选会跳过此配置。\n";
}
} // 匿名命名空间
std::string csv_header(const Options &o) {
    std::ostringstream out;
    header(out, o);
    auto result = out.str();
    if (!result.empty()) result.pop_back();
    return result;
}
// 只在本次请求内复用地形和天然资源。限制单批开销，给进度轮询、停止请求留出机会。
std::string scan_starts(Options o) {
    if (!o.with_starts()) throw std::invalid_argument("请选择领袖或随机玩家");
    if (!o.count || o.count > (o.flex ? 4u : 16u))
        throw std::invalid_argument("单图每批最多查询 16 个游戏种子，浮动 AI 时最多 4 个");
    Engine engine(o.config);
    engine.generate(o.first);
    const Map &map = engine.populate();
    const auto first_game = std::uint32_t(o.start.game_seed);
    std::ostringstream out;
    header(out, o);
    for (std::uint32_t i = 0; i < o.count; ++i) {
        o.start.game_seed = static_cast<std::int32_t>(first_game + i);
        search(engine, map, o.first, o, out);
    }
    return out.str();
}
void inspect(const Options &o) {
    Engine engine(o.config);
    const Map &m = engine.generate(o.first);
    StartResult starts;
    if (o.with_starts())
        starts = engine.predict_starts(o.start);
    else if (o.goods)
        engine.populate();
    const auto &c = o.config;
    std::cout << "地图种子 " << o.first << "  " << map_info(m.script).name << ' ' << m.width << "×"
              << m.height << "  气温 " << c.temperature << "  世界年龄 " << c.world_age << "  降雨 "
              << c.rainfall << "  海平面 " << c.sea << '\n';
    if (const auto &a = m.landmass; a.attempts)
        std::cout << "海陆生成 " << a.attempts << " 次  平移前最大陆块 " << a.largest << '/' << a.land
                  << " 格  向北平移 " << a.shift << " 行（负数向南）\n";
    if (o.goods)
        std::cout << (o.with_starts() ? (o.natural ? "保留的天然资源 " : "开局资源（* 为补放） ")
                                      : "天然资源 ")
                  << o.from << "–" << o.radius << " 环，" << (o.water ? "含水上" : "只计陆地")
                  << "，资源量 " << c.resources << "，开局 " << c.start << "，地脉 " << c.ley << '\n';
    if (o.with_starts()) print_starts(m, o, starts);
    std::cout << "自然奇观 " << m.wonders.size() << " 座，坐标从 0 开始，按实际占格列出。\n";
    if (o.wonder && !m.find(o.wonder)) std::cout << "未生成" << wonder_name(o.wonder) << '\n';
    for (const auto &w : m.wonders) {
        if (o.wonder && o.wonder != w.id) continue;
        Rim r = engine.rim(w);
        std::cout << w.id << ' ' << wonder_name(w.id) << ' ' << locations(m, w);
        if (o.with_starts()) {
            std::cout << "  距玩家 " << distance(m, starts.player(), w) << " 格";
            if (!starts.minor_starts.empty())
                std::cout << "  距最近城邦 " << nearest_city(m, w, starts) << " 格";
        }
        std::cout << "  陆地 " << r.land << " 丘陵 " << r.hills << " 树林 " << r.woods << " 雨林 "
                  << r.rainforest << " 带树丘陵 " << r.wood_hills << '\n';
        if (o.goods) {
            std::cout << "  ";
            print_goods(measure(m, &w, o, starts));
        }
    }
    std::cout << "奇观阶段随机数调用 " << m.calls.back() << "，状态 " << m.state << '\n';
    if (o.goods)
        std::cout << "资源阶段累计调用 " << m.resource_calls.back() << "，状态 " << m.resource_state
                  << '\n';
    if (o.with_starts())
        std::cout << "出生阶段新增调用 " << starts.calls << "，状态 " << starts.state << '\n';
}
int batch(const Options &o, const ProgressCallback &on_update, std::stop_token cancel) {
    interrupted.store(false, std::memory_order_relaxed);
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
            if (o.with_starts())
                e.predict_starts(o.start);
            else if (o.goods)
                e.populate();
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
            // 停止时只停止领取新块，已领取的块仍按序写完，避免中途缺行。
            while (!cancel.stop_requested() && !interrupted.load(std::memory_order_relaxed)) {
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
                        if (o.with_starts()) {
                            const auto s = e.predict_starts(o.start);
                            sum += s.state + std::uint32_t(s.player());
                        } else {
                            if (o.goods) e.populate();
                            sum += o.goods ? m.resource_state : m.state;
                        }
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
                const double rate = completed / std::chrono::duration<double>(now - begin).count();
                if (!o.benchmark && now - last >= std::chrono::seconds(2)) {
                    std::cerr << "已扫描 " << completed << '/' << o.count << "，命中 " << hits << "，"
                              << int(rate)
                              << " 张/秒\n";
                    last = now;
                }
                if (on_update && !o.benchmark)
                    on_update({completed, hits, o.count, rate, rows.view(), false});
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
    if (on_update && !o.benchmark)
        on_update({completed, hits, o.count, completed / seconds, {}, true});
    out.flush();
    if (!out) throw std::runtime_error("写入结果失败");
    return completed == o.count ? 0 : 130;
}
} // 命名空间 seedlab::cli
