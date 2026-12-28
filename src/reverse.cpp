#include "reverse.hpp"
#include "rules.hpp"
#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <thread>

namespace seedlab::cli {
namespace {
// 逐项比较，数值小的排在前面。使用枚举序号作为最后一项，消除线程完成次序的影响。
Rank priority(const Match &m, const SearchPlan &plan) {
    const auto &prefer = plan.prefer;
    const auto &g = m.goods;
    if (prefer == "city-gap")
        return {0, {-m.city, std::abs(m.start.minors - plan.cities.front()), m.first, m.second,
                    -g.monopolies, -g.singletons, -g.total, -g.lux}};
    int first = m.first;
    if (prefer == "goods") first = -g.total;
    if (prefer == "luxury") first = -g.lux;
    if (prefer == "singletons") first = -g.singletons;
    if (prefer == "monopolies") first = -g.monopolies;
    return {0, {first, m.first, m.second, -g.monopolies, -g.singletons, -g.total, -g.lux, -g.horses}};
}
bool better(const Match &a, const Match &b) {
    return a.rank == b.rank ? a.order < b.order : a.rank < b.rank;
}
void retain(std::vector<Match> &best, Match &&m, int keep) {
    if (!keep) {
        auto it = std::find_if(best.begin(), best.end(),
                               [&](const Match &v) { return v.start.leader == m.start.leader; });
        if (it == best.end())
            best.push_back(std::move(m));
        else if (better(m, *it))
            *it = std::move(m);
        return;
    }
    if (int(best.size()) == keep && !better(m, best.back())) return;
    auto pos = std::lower_bound(best.begin(), best.end(), m, better);
    best.insert(pos, std::move(m));
    if (int(best.size()) > keep) best.pop_back();
}
bool natural_passes(const Map &m, const Options &o, const Wonder *w) {
    const auto &p = o.plan;
    if (!p.prefilter()) return true;
    // 不将开局要求隐式下推到天然层。补偿与城邦清格都可能改变最终份数。
    auto g = measure(m, w, o, {});
    return g.total >= p.pre_total && g.lux >= p.pre_lux && g.singletons >= p.pre_singletons &&
           g.monopolies >= p.pre_monopolies;
}
StartConfig combination(const Options &o, std::uint64_t n) {
    const auto &p = o.plan;
    StartConfig c;
    c.minors = p.cities[n % p.cities.size()];
    n /= p.cities.size();
    c.ai = p.ais[n % p.ais.size()];
    n /= p.ais.size();
    c.leader = p.leaders[n % p.leaders.size()];
    c.game_seed =
        static_cast<std::int32_t>(std::uint32_t(o.start.game_seed) + std::uint32_t(n / p.leaders.size()));
    return c;
}
} // 匿名命名空间
int nearest_city(const Map &m, const Wonder &w, const StartResult &s) {
    int city = m.count();
    for (int i : s.minor_starts) city = std::min(city, distance(m, i, w));
    return city;
}
std::optional<std::pair<int, int>> player_distances(const Map &m, const Options &o, int player,
                                                     const Wonder *w, const Wonder *second, TargetPlots plots) {
    if (o.hemisphere && (player / m.width < m.height / 2 ? -1 : 1) != o.hemisphere) return {};
    // 只读开局结果，沿用引擎的六角环距（含东西接缝）；坐标不影响资源统计中心。
    const int d1 = plots.first >= 0 ? m.distance(player, plots.first) : w ? distance(m, player, *w) : 0;
    const int d2 = plots.second >= 0 ? m.distance(player, plots.second) : second ? distance(m, player, *second) : 0;
    if ((o.max_distance >= 0 && d1 > o.max_distance) || (o.second_distance >= 0 && d2 > o.second_distance))
        return {};
    return std::pair{d1, d2};
}
std::optional<Match> evaluate(const Engine &engine, const Map &m, const Options &o, const Wonder *w, const Wonder *second,
                              const Config &settings, const StartConfig &config, const StartResult &s,
                              const CheckValues &fixed, TargetPlots plots) {
    const int player = s.player();
    if (player < 0 || int(s.minor_starts.size()) != config.minors) return {};
    const auto distances = player_distances(m, o, player, w, second, plots);
    if (!distances) return {};
    const auto [d1, d2] = *distances;
    int city = w ? nearest_city(m, *w, s) : m.count();
    if (plots.first >= 0)
        for (int i : s.minor_starts) city = std::min(city, m.distance(i, plots.first));
    if (city < o.min_city_gap) return {};
    const bool fallback =
        std::find(s.major_fallback.begin(), s.major_fallback.end(), player) != s.major_fallback.end();
    Match result{settings, config, s.leaders.front(), {}, player, d1, d2, city,
                 s.player_ties, fallback, s.ocean_start >= 0};
    if (!check_resources(engine, m, o, s, w, fixed, result.goods, result.check_detail)) return {};
    return result;
}
SearchResult reverse_search(Engine &engine, const Map &m, const Options &o, const Wonder *w,
                            const Wonder *second, const CheckValues &fixed, TargetPlots plots, SearchStats &stats,
                            const std::function<bool()> &stopped,
                            const std::function<void(const SearchResult &)> &emit) {
    const auto &p = o.plan;
    SearchResult result;
    const auto count = p.trials_per_layer();
    // 地形只算一次。每份资源配置从地形缓存独立派生，不继承上一层的资源值。
    std::optional<rules::Session> terrain;
    if (o.program && !terrain.emplace(*o.program, engine, m).permits(rules::Stage::terrain)) return result;
    Config settings = o.config;
    std::mutex gate;
    std::exception_ptr error;
    std::atomic_bool failed{};
    for (int resources : p.levels)
        for (int start : p.starts)
            for (int ley : p.ley) {
                if (stopped()) {
                    result.complete = false;
                    break;
                }
                settings.resources = resources;
                settings.start = start;
                settings.ley = ley;
                engine.populate(resources, start, ley);
                if (!natural_passes(m, o, w)) continue;
                auto layer = terrain;
                if (layer && !layer->permits(rules::Stage::natural)) continue;
                if (!result.trials) ++stats.candidates;
                stats.scheduled += count;
                // 同一资源层内只读引擎。等待所有读者退出后才切换资源设置。
                // 排名模式只留少量最优解。全量模式限制每次暂存的组合数，按枚举顺序分段写出。
                // 锁定时把相邻的城邦数变体作为一个调度单元，不能跨线程或跨输出块拆开基准。
                const std::uint64_t stride = p.lock_player ? p.cities.size() : 1;
                const auto block = p.keep_all() ? std::min(count, 256 / stride * stride) : count;
                const auto base = result.trials;
                for (std::uint64_t begin = 0; begin < count; begin += block) {
                    const auto end = std::min(begin + block, count);
                    auto work = [&](unsigned offset) {
                        // 缓存按工作线程隔离，换席位后只让开局指标失效。
                        auto session = layer;
                        std::uint64_t done = 0;
                        try {
                            for (auto group = begin + offset * stride; group < end && !failed && !stopped();
                                 group += p.workers * stride) {
                                int baseline = -1;
                                for (auto j = group; j < group + stride; ++j) {
                                    if (j != group && (failed || stopped())) break;
                                    auto c = combination(o, j);
                                    auto seats = engine.predict_prepared(c);
                                    ++stats.trials;
                                    ++done;
                                    // 先取真实基准坐标，再过距离与资源门槛；基准未命中也允许变体命中。
                                    if (p.lock_player) {
                                        if (j == group) baseline = seats.player();
                                        if (seats.player() != baseline) continue;
                                    }
                                    if (seats.player() < 0 || int(seats.minor_starts.size()) != c.minors) continue;
                                    if (session && !session->permits(rules::Stage::start, &seats)) continue;
                                    auto match = evaluate(engine, m, o, w, second, settings, c, seats, fixed, plots);
                                    if (!match) continue;
                                    if (session) {
                                        auto points = session->points();
                                        if (!points) continue;
                                        match->points = *points;
                                        match->selected_tiles = session->selected_tiles();
                                        match->rank.penalty = -*points;
                                    } else match->rank = priority(*match, p);
                                    ++stats.passed;
                                    match->order = base + j;
                                    std::lock_guard lock(gate);
                                    ++result.passed;
                                    if (p.keep_all()) result.best.push_back(std::move(*match));
                                    else retain(result.best, std::move(*match), p.keep);
                                }
                            }
                            std::lock_guard lock(gate);
                            result.trials += done;
                        } catch (...) {
                            std::lock_guard lock(gate);
                            if (!error) error = std::current_exception();
                            failed = true;
                        }
                    };
                    {
                        std::vector<std::jthread> helpers;
                        for (unsigned i = 1; i < p.workers && i * stride < end - begin; ++i)
                            helpers.emplace_back(work, i);
                        work(0);
                    }
                    if (error) std::rethrow_exception(error);
                    if (p.keep_all() && !result.best.empty()) {
                        std::ranges::sort(result.best, {}, &Match::order);
                        emit(result);
                        result.best.clear();
                    }
                    if (result.trials - base < end || (end < count && stopped())) {
                        result.complete = false;
                        break;
                    }
                }
            }
    if (!p.keep) std::sort(result.best.begin(), result.best.end(), better);
    return result;
}
} // 命名空间 seedlab::cli
