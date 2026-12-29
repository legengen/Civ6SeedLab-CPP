#include "reverse.hpp"
#include "compute.hpp"
#if defined(SEEDLAB_GPU_STANDALONE) || defined(SEEDLAB_GPU_WEB)
#include "pipeline.hpp"
#endif
#include "atlas.hpp"
#include "expansion.hpp"
#ifdef SEEDLAB_ENABLE_PROFILING
#include "presentation/profile.hpp"
#endif
#include "rules.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

namespace seedlab::cli {
namespace {
using Clock = std::chrono::steady_clock;
using Count = std::uint64_t;
std::atomic_bool interrupted{false};
static_assert(std::atomic_bool::is_always_lock_free);
void stop(int) {
    interrupted.store(true, std::memory_order_relaxed);
}
bool fallback(const StartResult &s, int i) {
    return std::find(s.major_fallback.begin(), s.major_fallback.end(), i) != s.major_fallback.end();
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
    if (o.goods || o.auto_report) out << ",资源量,开局,地脉,计水上,起始环,结束环";
    if (o.goods) out << ",资源总数,奢侈数,马数,资源明细";
    if (!o.checks.empty()) out << (o.explicit_checks ? ",条件实测" : ",附加资源实测");
    if (o.with_starts())
        out << ",游戏种子,领袖键,文明,领袖,随机AI,城邦数,出生X,出生Y,距主奇观,距第二奇观,主奇观距最近城邦,"
               "玩家回退,同分格数,海洋席位,资源中心,仅天然";
    if (o.local_window() && !o.with_starts()) out << ",资源中心";
    if (o.local_window()) out << ",资源中心坐标";
    if (o.local_window() || o.same_resource) out << ",最多同种资源,同种份数";
    if (!o.targets.empty()) out << ",目标坐标,距目标,第二目标坐标,距第二目标,目标距最近城邦";
    if (o.luxury_report) out << ",孤品种数,可垄断种数,垄断明细";
    if (o.luxury_report || o.auto_report) out << ",每种改良上限";
    if (o.luxury_report) out << ",限定奢侈编号,孤品下限,垄断下限";
    if (o.config.excluded_wonders) out << ",排除奇观";
    if (o.excluded_cities) out << ",排除城邦";
    if (o.continent_singletons) out << ",达标大陆数,大陆孤品分布";
    if (o.cluster_singletons) out << ",聚类半径,扩张中心,区域孤品数,实际半径,覆盖大陆数,同陆块孤品数,区域孤品明细";
    if (o.program) out << ",方案评分";
    if (o.program && (o.program->sites || !o.program->areas.empty())) out << ",命中地块";
    if (o.program && o.program->sites) out << ",图内排名,本图保留";
    if (o.plan.keep_all()) out << ",图内组合序号";
    else if (o.plan.games) out << ",图内排名,本图尝试,本图达标,反查完整";
    out << '\n';
}
// 一张图内的配座缓存，天然层不变。城邦名单只在预览分配名称，不影响出生位置。
struct StartCache {
    std::vector<std::pair<StartConfig, StartResult>> entries;
    const StartResult &get(Engine &engine, const StartConfig &c) {
        for (auto &[key, result] : entries)
            if (key.game_seed == c.game_seed && key.ai == c.ai && key.minors == c.minors && key.leader == c.leader)
                return result;
        return entries.emplace_back(c, engine.predict_starts(c)).second;
    }
};
bool match_start(Engine &engine, const Map &m, const Options &o, const Wonder *w, const Wonder *second,
                 const CheckValues &fixed, Match &best, StartCache *cache) {
    StartConfig config = o.start;
    for (int delta : {0, -1, 1, -2, 2}) {
        if (delta && !o.flex) break;
        config.ai = o.start.ai + delta;
        if (!o.valid_ai(config.ai)) continue;
        std::optional<StartResult> temp;
        if (!cache) {
            if (o.hemisphere || (w && o.max_distance >= 0) || (second && o.second_distance >= 0)) {
                temp = engine.predict_if_player(config, [&](int i) {
                    return player_distances(m, o, i, w, second).has_value();
                });
                if (!temp) continue;
            } else {
                temp = engine.predict_starts(config);
            }
        }
        const auto &s = cache ? cache->get(engine, config) : *temp;
        auto match = evaluate(engine, m, o, w, second, o.config, config, s, fixed);
        if (!match || (best.start.ai > 0 &&
                       std::pair(match->first, match->second) >= std::pair(best.first, best.second)))
            continue;
        best = std::move(*match);
        if (!w || (!second && best.first == 1)) break;
    }
    return best.start.ai > 0;
}
struct Terrain {
    const Wonder *w{}, *second{};
    Rim rim;
    int gap{};
    TargetPlots plots{};
    CheckValues fixed{};
};
std::optional<Terrain> terrain(Engine &engine, const Map &m, const Options &o) {
    const Wonder *w = o.wonder ? m.find(o.wonder) : nullptr;
    if (o.wonder && !w) return {};
    const auto r = w ? engine.rim(*w) : Rim{};
    if (r.hills < o.hills || r.forest() < o.forest || r.wood_hills < o.both) return {};
    const Wonder *second = o.second ? m.find(o.second) : nullptr;
    int gap = m.count();
    if (o.second) {
        if (!second) return {};
        for (int i : second->tiles()) gap = std::min(gap, distance(m, i, *w));
        if (o.max_gap && gap > o.max_gap) return {};
    }
    Terrain result{w, second, r, gap};
    if (!check_fixed_terrain(engine, m, o, r, result.fixed)) return {};
    return result;
}
void row(std::ostream &out, const Map &m, std::int32_t seed, const Options &o, const Terrain &t,
         const Match &match, const LuxurySurvey *atlas = nullptr) {
    const auto &[w, second, r, gap, plots, fixed] = t;
    const Config &c = match.settings;
    const auto &g = match.goods;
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
    // 未生成资源时仍保留复现设置，预览和反查不依赖当前表单，也不把未计算写成 0。
    if (o.goods || o.auto_report)
        out << ',' << c.resources << ',' << c.start << ',' << c.ley << ',' << o.water << ','
            << (o.whole_map() ? 0 : o.from) << ',' << (o.whole_map() ? 0 : o.radius);
    if (o.goods) out << ',' << g.total << ',' << g.lux << ',' << g.horses << ',' << g.text();
    if (!o.checks.empty()) out << ',' << match.check_detail;
    const auto center = o.window == WindowCenter::plot ? "任意地块" : o.window == WindowCenter::settle ? "可坐城格"
                        : o.around_start ? "出生点" : "主奇观";
    if (o.with_starts()) {
        const auto &l = match.leader;
        int player = match.player;
        // 回放要保留玩家的选择方式，否则随机玩家会被当成固定领袖，后续 AI 名单随之改变。
        out << ',' << match.start.game_seed << ',' << (match.start.leader == "RANDOM" ? "RANDOM" : l.key)
            << ',' << l.civilization_name << ',' << l.name << ',' << match.start.ai << ','
            << match.start.minors << ',' << player % m.width << ',' << player / m.width << ',';
        if (w) out << match.first;
        out << ',';
        if (second) out << match.second;
        out << ',';
        if (w && match.city < m.count()) out << match.city;
        out << ',' << match.fallback << ',' << match.ties << ',' << match.ocean << ',' << center << ',' << o.natural;
    } else if (o.local_window()) out << ',' << center;
    if (o.local_window()) out << ',' << g.center % m.width << ':' << g.center / m.width;
    if (o.local_window() || o.same_resource) {
        const int id = g.most_common();
        out << ',';
        if (g.counts[id]) out << resource_name(id);
        out << ',' << g.counts[id];
    }
    if (plots.first >= 0) {
        auto write = [&](int i, int d) { out << i % m.width << ':' << i / m.width << ',' << d; };
        out << ',';
        write(plots.first, match.first);
        out << ',';
        if (plots.second >= 0) write(plots.second, match.second);
        else out << ',';
        out << ',';
        if (match.city < m.count()) out << match.city;
    }
    if (o.luxury_report) out << ',' << g.singletons << ',' << g.monopolies << ',' << g.luxury_text(m);
    if (o.luxury_report || o.auto_report) {
        if (o.max_improvements < 0) out << ",any";
        else out << ',' << o.max_improvements;
    }
    if (o.luxury_report) {
        out << ',';
        if (o.monopoly_resource >= 0) out << o.monopoly_resource;
        out << ',' << o.singletons << ',' << o.monopolies;
    }
    // 只为自定义池附加列；不改变历史默认任务的表头或索引。列内用竖线分隔。
    auto exclusions = [&](std::uint64_t mask, auto name) {
        char sep = ',';
        for (int id = 0; mask; ++id, mask >>= 1)
            if (mask & 1) { out << sep << name(id); sep = '|'; }
    };
    exclusions(o.config.excluded_wonders, wonder_name);
    exclusions(o.excluded_cities, [](int i) { return city_state_pool()[i].name; });
    if (atlas) out << ',' << atlas->qualifying(o.continent_singletons) << ',' << atlas->description(m);
    if (o.program) out << ',' << std::setprecision(17) << match.points;
    if (o.program && (o.program->sites || !o.program->areas.empty())) {
        out << ',';
        bool first = true;
        for (int i : match.selected_tiles) {
            if (!first) out << '|';
            first = false;
            out << i % m.width << ':' << i / m.width;
        }
    }
}
// 只在普通找图中提前否决。奢侈品之后才出现的马、总资源数等条件留给完整层。
bool populate_candidate(Engine &engine, const Wonder *w, const Options &o, LuxurySurvey &atlas, Cluster &area,
                        bool shared) {
    const bool specific = resource_group(o.resource) == 'L';
    if (!o.filters_luxury() && !o.lux && !specific && !o.has_luxury_check) {
        engine.populate();
        return true;
    }
    const auto rings = engine.neighborhoods();
    auto accept = [&](const Map &m) {
        if (!shared && o.has_luxury_check && !check_luxuries(m, o)) return false;
        if (o.singletons || o.monopolies || o.lux || specific) {
            const auto g = measure_layer(m, w, o, -1, m.resource);
            if (g.singletons < o.singletons || g.monopolies < o.monopolies || g.lux < o.lux ||
                (specific && g.counts[o.resource] < o.required))
                return false;
        }
        if (!o.continent_singletons && !o.cluster_singletons) return true;
        atlas = survey(m, m.resource);
        if (o.continent_singletons && atlas.qualifying(o.continent_singletons) < o.min_continents) return false;
        if (!o.cluster_singletons) return true;
        area = best_cluster(m, rings, atlas.unique_plots, o.cluster_radius, o.cluster_singletons);
        return area.center >= 0;
    };
    // 共享任务不能让某一组奢侈品不达标清空其他组仍需使用的天然层。
    return shared ? accept(engine.populate()) : engine.populate_if_luxuries(accept);
}
bool search(Engine &engine, const Map &m, std::int32_t seed, const Options &o, std::ostream &out,
            std::vector<RankedRow> *ranked = nullptr, const Terrain *prepared = nullptr, StartCache *cache = nullptr) {
    auto t = prepared ? std::optional{*prepared} : terrain(engine, m, o);
    if (!t) return false;
    Match match;
    match.settings = o.config;
    if (o.program) {
        rules::Session session(*o.program, engine, m);
        if (o.program->sites) {
            engine.populate();
            const auto hits = session.rank_sites(o);
            int position = 0;
            for (const auto &[tile, points] : hits) {
                match.points = points;
                match.selected_tiles = {tile};
                // 结果、预览与反查始终用当前中心，不因同时指定奇观而偏移。
                match.goods = measure_window(m, engine.neighborhoods()[tile], o, session.resource_totals(false));
                match.goods.center = tile;
                std::ostringstream line;
                row(line, m, seed, o, *t, match);
                line << ',' << ++position << ',' << hits.size();
                if (ranked) ranked->push_back({Rank{-points}, std::move(line).str()});
                else out << line.view() << '\n';
            }
            return !hits.empty(); // 命中按地图计数，结果按中心逐行保存。
        }
        if (!session.permits(rules::Stage::terrain)) return false;
        engine.populate();
        if (!session.permits(rules::Stage::natural)) return false;
        auto points = session.points();
        if (!points) return false;
        match.points = *points;
        match.selected_tiles = session.selected_tiles();
        match.goods = measure(m, t->w, o, {});
        std::ostringstream line;
        row(line, m, seed, o, *t, match);
        out << line.view() << '\n';
        if (ranked) ranked->push_back({Rank{-*points}, std::move(line).str()});
        return true;
    } else if (o.with_starts()) {
        if (!match_start(engine, m, o, t->w, t->second, t->fixed, match, cache)) return false;
    } else if (o.goods) {
        LuxurySurvey atlas;
        Cluster area;
        // 逐格模式不能拿主奇观附近的奢侈品做预筛，目标窗口可能在另一片大陆。
        if (o.local_window()) engine.populate();
        else if (!populate_candidate(engine, t->w, o, atlas, area, cache != nullptr)) return false;
        if (!check_resources(engine, m, o, {}, t->w, t->fixed, match.goods, match.check_detail)) return false;
        if (o.continent_singletons || o.cluster_singletons) {
            if (!o.cluster_singletons) {
                row(out, m, seed, o, *t, match, &atlas);
                out << '\n';
                return true;
            }
            std::ostringstream line;
            row(line, m, seed, o, *t, match, o.continent_singletons ? &atlas : nullptr);
            line << ',' << o.cluster_radius << ',' << area.center % m.width << ':' << area.center / m.width
                 << ',' << area.plots.size() << ',' << area.radius << ',' << area.continents << ','
                 << area.land_total << ',';
            for (int i : area.plots) {
                if (i != area.plots.front()) line << " · ";
                line << resource_name(m.resource[i]) << '(' << i % m.width << "，" << i / m.width << ')';
            }
            out << line.view() << '\n';
            if (ranked) {
                Rank rank{-double(area.plots.size()), {area.radius, area.sum, -area.land_total}};
                ranked->push_back({rank, std::move(line).str()});
            }
            return true;
        }
    } else if (!o.checks.empty()) {
        match.check_detail = describe_checks(o, t->fixed);
    }
    row(out, m, seed, o, *t, match);
    out << '\n';
    return true;
}
// 表头只编译一次。不同条件组可能分别输出逐格、孤品、出生或纯地形列，未计算的列留空。
struct SchemeTable {
    struct Group {
        const Options &options;
        unsigned scheme, index;
        std::vector<std::size_t> columns;
    };
    std::vector<Group> groups;
    std::vector<std::string> fields;
    explicit SchemeTable(const Options &o) {
        unsigned id = 0;
        for (const auto &scheme : o.schemes) {
            ++id;
            unsigned index = 0;
            for (const auto &options : scheme.groups) {
                auto &g = groups.emplace_back(Group{options, id, ++index, {}});
                const auto line = csv_header(options);
                std::string_view rest = line;
                while (!rest.empty()) {
                    auto name = take_csv_field(rest);
                    auto it = std::ranges::find(fields, name);
                    g.columns.push_back(it - fields.begin());
                    if (it == fields.end()) fields.emplace_back(name);
                }
            }
        }
    }
    std::string title() const {
        std::string text = "地图种子,方案编号,筛选方案,条件组,命中方案编号";
        for (std::size_t i = 1; i < fields.size(); ++i) text += ',' + fields[i];
        return text;
    }
};
bool search_schemes(Engine &engine, const Map &m, std::int32_t seed, const Options &o, const SchemeTable &table,
                    std::vector<RankedRow> &ranked) {
    // populate 会补地貌；所有组的一环必须先在同一份奇观阶段快照上测完。
    struct Candidate { const SchemeTable::Group *group; Terrain terrain; };
    std::vector<Candidate> candidates;
    for (const auto &g : table.groups)
        if (auto t = terrain(engine, m, g.options)) candidates.push_back({&g, *t});
    if (candidates.empty()) return false;
    StartCache cache;
    std::vector<std::pair<const SchemeTable::Group *, std::string>> matches;
    std::string ids;
    for (const auto &[g, t] : candidates) {
        // 组内取交集，组间按优先顺序取并集；绝不能因为一个方案命中就跳过其他方案。
        if (!matches.empty() && matches.back().first->scheme == g->scheme) continue;
        std::ostringstream line;
        if (!search(engine, m, seed, g->options, line, nullptr, &t, candidates.size() > 1 ? &cache : nullptr))
            continue;
        matches.emplace_back(g, std::move(line).str());
        if (!ids.empty()) ids += '|';
        ids += std::to_string(g->scheme);
    }
    if (matches.empty()) return false;
    std::vector<std::string_view> values(table.fields.size());
    bool first = true;
    for (const auto &[g, line] : matches) {
        std::string_view rest(line);
        rest.remove_suffix(1); // search 末尾的换行符。
        std::ranges::fill(values, std::string_view{});
        for (auto col : g->columns) values[col] = take_csv_field(rest);
        if (!rest.empty()) throw std::logic_error("方案结果和列数不一致");
        std::ostringstream out;
        out << values.front() << ',' << g->scheme << ',' << o.schemes[g->scheme - 1].name << ',' << g->index << ',' << ids;
        for (std::size_t i = 1; i < values.size(); ++i) out << ',' << values[i];
        ranked.push_back({{}, std::move(out).str(), g->scheme, first});
        first = false;
    }
    return true;
}
void write_reverse(const SearchResult &result, const Map &m, std::int32_t seed, const Options &o,
                   const Terrain &t, std::ostream &out, std::vector<RankedRow> &ranked) {
    int index = 0;
    for (const auto &match : result.best) {
        std::ostringstream line;
        row(line, m, seed, o, t, match);
        if (o.plan.keep_all()) line << ',' << match.order + 1;
        else line << ',' << ++index << ',' << result.trials << ',' << result.passed << ',' << result.complete;
        out << line.view() << '\n';
        ranked.push_back({match.rank, std::move(line).str()});
    }
}
void print_goods(const Map &m, const Goods &g) {
    std::cout << "资源 " << g.total << " 奢侈 " << g.lux << " 马 " << g.horses << "  " << g.text() << '\n';
    std::cout << "  孤品 " << g.singletons << " 种，可垄断 " << g.monopolies << " 种  " << g.luxury_text(m) << '\n';
}
void print_starts(const Map &m, const Options &o, const StartResult &s, const Engine &engine) {
    if (s.overlapping_starts) throw std::runtime_error("城邦回退与主文明同格，请调整人数或种子");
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
    print_goods(m, measure(m, nullptr, o, s));
    std::cout << "文明席位（首位为玩家）\n";
    for (std::size_t i = 0; i < s.seats.size(); ++i) {
        int j = s.seats[i];
        std::cout << "  " << i + 1 << ' ' << s.leaders[i].name << ' ' << xy(m, j);
        if (j == s.ocean_start) std::cout << " 海洋";
        if (fallback(s, j)) std::cout << " 回退";
        std::cout << '\n';
    }
    const auto cities = int(s.minor_starts.size()) == o.start.minors
                            ? engine.predict_cities(s, o.excluded_cities) : CityAssignment{};
    std::cout << "城邦位置";
    for (int j : s.minor_starts) {
        const auto it = std::ranges::find(cities.seats, j);
        if (it != cities.seats.end()) {
            const auto &city = cities.roster[it - cities.seats.begin()];
            std::cout << "\n  " << city.name << "（" << city.category << "）";
        }
        std::cout << ' ' << xy(m, j);
        if (std::find(s.minor_fallback.begin(), s.minor_fallback.end(), j) != s.minor_fallback.end())
            std::cout << "回退";
    }
    std::cout << '\n';
    if (int(s.minor_starts.size()) != o.start.minors)
        std::cout << "城邦未全部分配，批量筛选会跳过此配置。\n";
}
} // 匿名命名空间
#ifdef SEEDLAB_GPU_WEB
// 每个任务只编译一次列映射。GPU 只替换生成前缀，仍按原条件和排名语义逐张判断。
MapScreener make_screener(const Options &o) {
    return [&o, table = SchemeTable(o)](Engine &e, const Map &map, std::int32_t seed) {
        MapRows rows;
        if (!table.groups.empty()) {
            search_schemes(e, map, seed, o, table, rows);
        } else {
            std::ostringstream out;
            if (search(e, map, seed, o, out, &rows) && rows.empty()) {
                auto line = std::move(out).str();
                line.pop_back(); // 普通 CSV 去掉行尾换行；聚类结果由 search 自带排名。
                rows.push_back({{}, std::move(line)});
            }
        }
        return rows;
    };
}
#endif
#if defined(SEEDLAB_GPU_STANDALONE) || defined(SEEDLAB_GPU_WEB)
// 实际扫描只跑混合后端。每槽最多暂存一批 CSV 行，与扫描总张数无关。
int gpu_scan(const Options &o) {
    using namespace mapgpu;
    if (!o.seeds.empty() || o.plan.games || !o.schemes.empty() || !o.targets.empty())
        throw std::invalid_argument("GPU 扫描仅支持连续种子普通筛选，请使用 --first 和 --count");
    const int batch = int(std::min<std::uint64_t>(default_batch(), o.count));
#ifdef SEEDLAB_ENABLE_PROFILING
    const bool profile = o.profile;
#else
    constexpr bool profile = false;
#endif
    Device gpu(o.config, batch, profile);
    gpu.configure(o.config);
    std::array<std::vector<std::string>, Slots> rows;
    Workers<std::string> pool(
        o.config, int(o.threads), 2, profile,
        [&](Engine &engine, Stage, std::int32_t seed, const Snapshot *snap, const Geography *geo) {
            GpuBridge::terrain(engine, seed, snap);
            GpuBridge::volcanoes(engine, geo);
            std::ostringstream out;
            search(engine, GpuBridge::finish(engine, geo), seed, o, out);
            return std::move(out).str();
        });
    std::ofstream csv;
    if (!o.csv.empty()) {
        if (std::filesystem::exists(o.csv)) throw std::runtime_error("结果文件已存在，请换一个文件名");
        csv.open(o.csv, std::ios::binary);
        if (!csv) throw std::runtime_error("无法创建结果文件");
        csv << "\xef\xbb\xbf";
    }
    std::ostream &out = csv.is_open() ? csv : std::cout;
    out << csv_header(o) << '\n';
    interrupted.store(false, std::memory_order_relaxed);
    std::signal(SIGINT, stop);
    std::uint64_t hits = 0, completed = 0;
    auto last = Clock::now();
    const auto begin = last;
    auto report = [&](const char *what) {
        last = Clock::now();
        const double seconds = std::chrono::duration<double>(last - begin).count();
        std::cerr << what << "，扫描 " << completed << '/' << o.count << "，命中 " << hits << "，"
                  << (seconds ? completed / seconds : 0) << " 张/秒\n";
    };
    [[maybe_unused]] const auto stats = pipeline(
        pool, gpu, Stage::wonders, U(o.first), o.count, batch,
        [&](std::uint64_t k, std::size_t n) {
            auto &slot = rows[k % Slots];
            slot.resize(n);
            return std::span(slot);
        },
        [&](std::uint64_t k) {
            const auto &slot = rows[k % Slots];
            for (const auto &row : slot)
                if (!row.empty()) {
                    out << row;
                    ++hits;
                }
            out.flush();
            if (!out) throw std::runtime_error("写入结果失败");
            completed += slot.size();
            if (Clock::now() - last >= std::chrono::seconds(2)) report("进行中");
        },
        [] { return interrupted.load(std::memory_order_relaxed); });
#ifdef SEEDLAB_ENABLE_PROFILING
    if (profile) {
        using Ms = std::chrono::duration<double, std::milli>;
        const auto busy = pool.drain();
        const auto total = pool.take_profile();
        std::cerr << "pipeline: worker_ms=" << Ms(busy).count() << " prepare_wait_ms=" << Ms(stats.prepare).count()
                  << " wait_ms=" << Ms(stats.wait).count() << " backpressure_ms=" << Ms(stats.backpressure).count()
                  << " kernels_ms=" << stats.device.kernels_ms << " d2h_ms=" << stats.device.download_ms << '\n';
        print_profile(std::cerr, std::span(&total, 1), completed);
    }
#endif
    report(completed == o.count ? "完成" : "已中止");
    return completed == o.count ? 0 : 130;
}
#endif
std::string csv_header(const Options &o) {
    if (!o.schemes.empty()) return SchemeTable(o).title();
    std::ostringstream out;
    header(out, o);
    auto result = out.str();
    if (!result.empty()) result.pop_back();
    return result;
}
// 只在本次请求内复用地形和天然资源。限制单批开销，给进度轮询、停止请求留出机会。
std::string scan_starts(Options o) {
    if (!o.seeds.empty()) throw std::invalid_argument("单图查询请填写一个地图种子");
    if (o.plan.games) throw std::invalid_argument("批量反查请使用 /api/reverse/scan");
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
        std::cout << "海陆生成 " << a.attempts << " 次  最大陆块 " << a.largest << '/' << a.land << " 格\n";
    if (o.goods)
        std::cout << (o.with_starts() ? (o.natural ? "保留的天然资源 " : "开局资源（* 为补放） ")
                                      : "天然资源 ")
                  << o.from << "–" << o.radius << " 环，" << (o.water ? "含水上" : "只计陆地")
                  << "，资源量 " << c.resources << "，开局 " << c.start << "，地脉 " << c.ley << '\n';
    if (o.with_starts()) print_starts(m, o, starts, engine);
    if (o.goods && o.whole_map()) {
        const auto all = measure(m, nullptr, o, starts);
        std::cout << "全图孤品 " << all.singletons << " 种，可垄断 " << all.monopolies << " 种  "
                  << all.luxury_text(m) << '\n';
    }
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
            print_goods(m, measure(m, &w, o, starts));
        }
    }
    std::cout << "奇观阶段随机数调用 " << m.calls.back() << "，状态 " << m.state << '\n';
    if (o.goods)
        std::cout << "资源阶段累计调用 " << m.resource_calls.back() << "，状态 " << m.resource_state
                  << '\n';
    if (o.with_starts())
        std::cout << "出生阶段新增调用 " << starts.calls << "，状态 " << starts.state << '\n';
}
int batch(const Options &o, const ProgressCallback &on_update, std::stop_token cancel,
          SearchStats *progress) {
    SearchStats local;
    SearchStats &stats = progress ? *progress : local;
    // 网页任务由各自的停止令牌控制。仅命令行批次接管 Ctrl+C，工作线程异常只影响本批次。
    std::atomic_bool failed{false};
    const bool cli = !cancel.stop_possible();
    if (cli) interrupted.store(false, std::memory_order_relaxed);
    auto stopped = [&] {
        return cancel.stop_requested() || failed.load(std::memory_order_relaxed) ||
               (cli && interrupted.load(std::memory_order_relaxed));
    };
    std::ofstream csv;
    if (!o.csv.empty()) {
        if (std::filesystem::exists(o.csv)) throw std::runtime_error("结果文件已存在，请换一个文件名");
        csv.open(o.csv, std::ios::binary);
        if (!csv) throw std::runtime_error("无法创建结果文件");
        csv << "\xef\xbb\xbf";
    }
    std::ostream &out = csv.is_open() ? csv : std::cout;
    const SchemeTable schemes(o);
    if (!o.benchmark && !on_update) out << csv_header(o) << '\n';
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
    if (cli) std::signal(SIGINT, stop);
    std::atomic<Count> next{0};
    const bool sites = o.program && o.program->sites;
    // 全保留时一张图就可能有数千行；以单图提交断点，不再额外拼接一份整块 CSV。
    const Count block = o.plan.games || sites ? 1 : std::clamp<Count>(o.count / (4 * o.threads), 1, o.benchmark ? 16 : 8);
    // 普通扫描只暂存结果，不保留地图。窗口按输入序号定位，慢块始终有空位，不能被后续块挤掉。
    struct Finished {
        Count end{}, found{};
        std::string rows;
        std::vector<RankedRow> ranked;
    };
    std::vector<Finished> window(o.benchmark || o.plan.games ? 0 : 2 * o.threads);
    Count completed = 0, hits = 0, committed = 0;
    bool contiguous = true;
    // 耗时差异大的反查任务允许空结果先返回。每个尚未写入的区间都被一张在途地图隔开。
    std::map<Count, Count> skipped;
    std::uint32_t checksum = 0;
    std::exception_ptr error;
    std::mutex gate;
    std::condition_variable ready;
#ifdef SEEDLAB_ENABLE_PROFILING
    std::vector<diagnostics::Profile> profiles(o.profile ? o.threads : 0);
#endif
    auto last = Clock::now();
    const auto begin = last;
    // 持有 gate 时发布，回调结束后才允许复用行和排名存储。
    auto publish = [&](Count found, std::string_view rows, std::span<const RankedRow> ranked,
                       Count checkpoint, Count trials = 0, Count passed = 0) {
        if (!o.plan.keep_all()) hits += found;
        if (!on_update && found && !o.plan.keep_all()) {
            out << rows;
            if (!schemes.groups.empty() || sites)
                for (const auto &r : ranked) out << r.csv << '\n';
            out.flush();
            if (!out) throw std::runtime_error("写入结果失败");
        }
        const auto now = Clock::now();
        const double rate = completed / std::chrono::duration<double>(now - begin).count();
        if (now - last >= std::chrono::seconds(2)) {
            std::cerr << "已扫描 " << completed << '/' << o.count << "，命中 " << hits << "，" << int(rate)
                      << " 张/秒\n";
            last = now;
        }
        if (on_update) on_update({completed, hits, o.count, rate, rows, false, ranked, checkpoint, trials, passed});
    };
    auto worker = [&](unsigned index) {
        Engine &e = engines[index];
#ifdef SEEDLAB_ENABLE_PROFILING
        diagnostics::ProfileSession session(o.profile ? &profiles[index] : nullptr);
#endif
        try {
            // 普通扫描写完已领取的块。反查还会在组合间检查停止，保留各图已算出的最佳方案。
            while (!stopped()) {
                const Count from = next.fetch_add(block, std::memory_order_relaxed);
                if (from >= o.count) break;
                const Count end = std::min(from + block, o.count);
                std::ostringstream rows;
                std::uint32_t sum = 0;
                Count found = 0;
                bool complete = true;
                Count trials = 0, passed = 0;
                std::vector<RankedRow> ranked;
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
                    } else if (!schemes.groups.empty()) {
                        found += search_schemes(e, m, seed, o, schemes, ranked);
                    } else if (o.plan.games) {
                        auto t = terrain(e, m, o);
                        if (!t) continue;
                        t->plots = o.target(j);
                        // 全量输出沿用地图提交顺序，等待时每个工作线程至多持有一段结果。
                        bool wrote = false;
                        auto emit = [&](const SearchResult &part) {
                            write_reverse(part, m, seed, o, *t, rows, ranked);
                            std::unique_lock lock(gate);
                            ready.wait(lock, [&] { return error || committed == from; });
                            if (error) std::rethrow_exception(error);
                            if (!on_update) {
                                out << rows.view();
                                out.flush();
                                if (!out) throw std::runtime_error("写入结果失败");
                            }
                            if (!wrote) ++hits;
                            wrote = true;
                            if (on_update) {
                                const double elapsed = std::chrono::duration<double>(Clock::now() - begin).count();
                                on_update({completed, hits, o.count, completed / elapsed, rows.view(), false, ranked});
                            }
                            rows.str({});
                            ranked.clear();
                        };
                        auto result = reverse_search(e, m, o, t->w, t->second, t->fixed, t->plots, stats, stopped, emit);
                        complete = result.complete;
                        trials = result.trials;
                        passed = result.passed;
                        found += result.passed > 0;
                        if (!o.plan.keep_all()) write_reverse(result, m, seed, o, *t, rows, ranked);
                    } else
                        found += search(e, m, seed, o, rows, &ranked);
                }
                std::unique_lock lock(gate);
                if (o.benchmark) {
                    completed += end - from;
                    hits += found;
                    checksum += sum;
                    continue;
                }
                if (!o.plan.games) {
                    ready.wait(lock, [&] { return error || from < committed + block * window.size(); });
                    if (error) return;
                    window[from / block % window.size()] = {end, found, std::move(rows).str(), std::move(ranked)};
                    if (from != committed) continue;
                    // 只有补齐缺口的线程推进断点，空块和命中块按同一顺序提交。
                    while (committed < o.count) {
                        auto &slot = window[committed / block % window.size()];
                        if (!slot.end) break;
                        auto part = std::exchange(slot, {});
                        completed = committed = part.end;
                        publish(part.found, part.rows, part.ranked, committed);
                    }
                    lock.unlock();
                    ready.notify_all();
                    continue;
                }
                // 反查保留逐图流式写出；预筛淘汰的地图可以先返回，未完成的块不能越过断点。
                if (found || (on_update && (trials || !complete)))
                    ready.wait(lock, [&] { return error || committed == from; });
                if (error) return;
                const auto frontier = committed;
                if (from == committed) {
                    committed = end;
                    if (auto it = skipped.find(end); it != skipped.end()) {
                        committed = it->second;
                        skipped.erase(it);
                    }
                } else {
                    // 只合并不需要写 CSV 的空区间，不缓存整批地图或结果。
                    auto right = skipped.lower_bound(from);
                    auto left = from, limit = end;
                    if (right != skipped.begin() && std::prev(right)->second == from) {
                        left = std::prev(right)->first;
                        skipped.erase(std::prev(right));
                    }
                    if (right != skipped.end() && right->first == end) {
                        limit = right->second;
                        skipped.erase(right);
                    }
                    skipped.emplace(left, limit);
                }
                if (complete) completed += end - from;
                contiguous = contiguous && complete;
                publish(found, rows.view(), ranked, contiguous && from == frontier ? committed : 0, trials, passed);
                lock.unlock();
                if (from == frontier) ready.notify_all();
            }
        } catch (...) {
            std::lock_guard lock(gate);
            if (!error) error = std::current_exception();
            failed.store(true);
            ready.notify_all();
        }
    };
    {
        std::vector<std::jthread> pool;
        try {
            for (unsigned i = 0; i < engines.size(); ++i) pool.emplace_back(worker, i);
        } catch (...) {
            failed.store(true);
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
#ifdef SEEDLAB_ENABLE_PROFILING
    if (o.profile) print_profile(std::cerr, profiles, completed);
#endif
    if (on_update && !o.benchmark)
        on_update({completed, hits, o.count, completed / seconds, {}, true});
    if (o.plan.games)
        std::cerr << "进入反查 " << stats.candidates << " 张，尝试 " << stats.trials << " 组，达标 "
                  << stats.passed << " 组\n";
    if (!on_update) {
        out.flush();
        if (!out) throw std::runtime_error("写入结果失败");
    }
    return completed == o.count ? 0 : 130;
}
} // 命名空间 seedlab::cli
