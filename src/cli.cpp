#include "cli.hpp"
#include "recipe.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>
#endif
namespace seedlab::cli {
namespace {
[[maybe_unused]] constexpr auto help = R"(文明 VI 种子筛选器 · 离线预测，需在相同设置下实机复核
  seedlab plan 方案.txt [--check]  运行或仅检查完整筛选方案
  seedlab serve [--port 8765|auto]  启动本机网页与进度查询接口
  seedlab serve --open  自动选择端口并打开本机网页（Windows、macOS）
  seedlab inspect 392215087 --leader QIN --game 93300000 --ai 13 --minors 18 --resources 1
  seedlab scan --count 100 --leader 彼得 --wonder 19 --max-distance 5 --lux 2 --flex
  seedlab inspect 392215087 [--goods] [--radius 3]
  seedlab scan --first 392215087 --count 100 --wonder 15 --hills 8 --both 7
  seedlab scan --seeds seeds.txt --wonder 45 --lux 1 --horses 1 --radius 3 --csv hits.csv
  seedlab scan --first -500 --count 1000 --wonder 19 --second 12 --max-gap 12
  seedlab scan --count 1000 --singletons 1 --monopolies 2 --max-improvements 1
  seedlab scan --count 100 --wonder 15 --both 6 --leaders QIN,PETER --games 50 --ai-list 11,10,12
  seedlab bench --count 500 --threads 1 --warmup 20 [--goods]
  seedlab list

地图参数（括号内为默认值）
  --map 地图英文键或中文全名（默认 lakes 千湖），运行 seedlab list 查看全部地图
        高地忽略世界年龄和海平面；七大汪洋忽略海平面；内海忽略海平面和降雨量；
        倾斜轴线忽略气温；随机（shuffle）由脚本自行决定地形和气候。
  --size 0决斗 1极小 2小 3标准 4大 5巨大(5)
  --temperature 1炎热 2标准 3寒冷(3)
  --age 1新 2标准 3古老(1)           --rainfall 1干旱 2标准 3潮湿 4随机(3)
  --sea 1低 2标准 3高(2)             --resources 1稀少 2标准 3丰富(3)
  --exclude-wonders 排除的自然奇观（中文全名或编号，英文逗号分隔），在生成前应用
  --start 1平衡 2标准 3传奇(3)       --ley 0关闭 1开启(1)

出生点参数（指定 --leader 后启用，inspect / scan / bench 均可用）
  --leader 领袖键、中文名或 RANDOM（玩家也随机），省略时跳过出生点计算
  --game 游戏种子(93300000)
  --ai 随机 AI 数 1–19(1/3/5/7/9/11)   --minors 城邦数 0–24(3/6/9/12/15/18)，默认值按尺寸变化
  --exclude-city-states 排除的城邦（中文全名或键，英文逗号分隔），不改变城邦数量
  inspect 列出所有文明和城邦坐标、玩家附近资源、奇观距离及同分风险。
  --natural 只计开局后仍保留的天然资源，默认计入开局补放资源
  scan 可用 --around start|wonder 选择资源统计中心，启用出生点时默认 start
  --max-distance 玩家距主目标上限    --second-distance 玩家距第二目标上限
  --min-city-gap 主目标距城邦下限   --flex 追加尝试 AI 数 ±1、±2 并择近

批量反查（仅 scan，参数列表用英文逗号分隔，默认沿用单值设置）
  --seed-list 地图种子列表（英文逗号分隔），也可使用 --seeds 文件或连续区间
  --targets X:Y 或 X:Y+X:Y  按坐标反查，不能与奇观混用。多图可按输入顺序用英文逗号分隔
  --games 每张候选图从 --game 起连续尝试 1–100000 个游戏种子
  --leaders 多个领袖键或 all（全部固定领袖），也可用 --leader 指定一个领袖或 RANDOM
  --ai-list AI 数列表     --minor-list 城邦数列表   --resource-list 资源档位列表
  --start-list 起始位置列表    --ley-list 地脉列表（0,1）
  --lock-player 仅保留玩家位置与 --minor-list 首项相同的配置
  --prefer distance 距离优先（默认）或 goods、luxury、singletons、monopolies、city-gap（目标离城邦最远）
  --keep 每图保留前 1–10 组（默认 1），leader 每个指定领袖各留一组，all 保留全部命中
  --pre-min-res 天然资源下限   --pre-lux 天然奢侈下限   --pre-singletons 天然孤品下限
  --report-luxury 反查排序和预筛限定的奢侈品编号，不添加筛选门槛
  --pre-monopolies 天然垄断下限。预筛按主奇观周围，无奇观时按全图，默认全部关闭。

扫描条件（同时满足，距离按奇观所有占格取最小值）
  --wonder 主奇观编号，scan 可指定主奇观或领袖。--second 第二奇观编号，--max-gap 两者最大距离
  --hills 一环丘陵下限   --forest 一环树林和雨林总数下限   --both 一环带树丘陵下限
  --goods 统计天然资源   --from 起始环(1)   --radius 结束环(3)   --water 计入水上资源
  --report auto|full 普通找图按条件计算或输出完整资源及垄断明细；省略保留原有输出
  --lux 奢侈数下限   --horses 马数下限   --min-res 资源总数下限   --resource 编号 --min 数量下限(1)
  --same-resource 数量  任意一种资源单独达到下限，不合计不同品种
  --checks "wonder:1:3:42:ge:5:land:final;start:1:10:42:ge:10:land:final"  筛选条件，逐条同时满足
    中心(start/wonder/second/window/world):起始环:结束环:指标(total/lux/strategic/bonus/same/编号):ge/le/eq:数量:land/water/all:final/natural
    地形指标用 land:final，例如 wonder:1:1:wood-hills:ge:7:land:final （一环林丘至少 7 格）
    孤品 singletons、可垄断 monopolies 可在来源后加 :奢侈编号或any，垄断还可加 :每种改良上限或any（默认2）
    例如 start:1:3:singletons:ge:1:land:final;wonder:1:5:monopolies:ge:2:land:final:any:1
  --hemisphere south|north  限制玩家出生半球
  --around plot|settle  在任意格或可坐城格中找同一中心（1–4 环），可叠加单次开局筛选
  --continent-singletons 每洲陆地孤品下限   --min-continents 达标大陆数下限（默认 1，仅普通找图）
  --cluster-singletons 同一连通陆块窗口内的孤品下限   --cluster-radius 聚类半径（默认 10，可跨洲）
  --singletons 孤品种数下限   --monopolies 可垄断种数下限   --monopoly-resource 限定奢侈品编号
  --max-improvements 每种最多改良几处(默认 2，0 仅坐城，any 不限)，逐种独立估算。
  未选奇观、领袖和逐格中心时按全图筛选，不设环数。可只填 --min-res，合计加成、奢侈和战略资源。
  孤品为全图仅一份的奢侈品。孤品与垄断条件可选。
  指定资源条件会自动打开资源统计。默认不统计水上资源和地脉，全图分母不受此限制。
  --threads 线程数   --csv 新结果文件   --seeds UTF-8 种子清单（空白分隔）
  连续扫描从 --first (0) 开始，--count 为张数，超过 2147483647 后回绕。按 Ctrl+C 中止。
)";
using Args = std::vector<std::string>;
Args arguments(int argc, char **argv) {
#ifdef _WIN32
    // 直接从宽字符命令行读取，保留中文目录和文件名。
    (void)argv;
    auto wide = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!wide) throw std::runtime_error("无法读取命令行");
    Args args;
    for (int i = 0; i < argc; ++i) {
        auto u = std::filesystem::path(wide[i]).u8string();
        args.emplace_back(reinterpret_cast<const char *>(u.data()), u.size());
    }
    LocalFree(wide);
    return args;
#else
    return {argv, argv + argc};
#endif
}
std::int64_t number(const std::string &s, std::int64_t low, std::int64_t high, std::string_view key) {
    std::int64_t v = 0;
    auto last = s.data() + s.size();
    auto [end, ec] = std::from_chars(s.data(), last, v);
    if (ec != std::errc{} || end != last || v < low || v > high)
        throw std::invalid_argument(std::string(key) + " 需要 " + std::to_string(low) + " 至 " +
                                    std::to_string(high) + " 的整数，收到 " + s);
    return v;
}
std::int32_t parse_seed(const std::string &s) {
    return static_cast<std::int32_t>(number(s, INT32_MIN, INT32_MAX, "地图种子"));
}
std::vector<std::int32_t> read_seeds(const std::filesystem::path &file) {
    std::ifstream input(file);
    if (!input) throw std::invalid_argument("无法打开种子清单");
    std::vector<std::int32_t> seeds;
    std::string text;
    while (input >> text) {
        if (seeds.empty() && text.starts_with("\xef\xbb\xbf")) text.erase(0, 3);
        if (!text.empty()) seeds.push_back(parse_seed(text));
    }
    if (input.bad() || seeds.empty()) throw std::invalid_argument("清单不可读或为空");
    return seeds;
}
std::string leader_key(const std::string &name) {
    if (name == "RANDOM" || name == "random" || name == "随机") return "RANDOM";
    return std::string(find_leader(name).key);
}
template <class T, class Convert>
void read_list(std::vector<T> &dest, const std::string &text, Convert convert, const std::string &key) {
    std::size_t pos = 0;
    while (true) {
        auto comma = text.find(',', pos);
        auto part = text.substr(pos, comma - pos);
        if (part.empty()) throw std::invalid_argument(key + " 列表中有空项");
        auto item = convert(part);
        if (std::find(dest.begin(), dest.end(), item) != dest.end())
            throw std::invalid_argument(key + " 列表中有重复项 " + part);
        dest.push_back(item);
        if (comma == text.npos) break;
        pos = comma + 1;
    }
}
// 所有参数读完再校验坐标，避免 --size 和坐标的先后顺序影响边界。
int parse_plot(const Options &o, const std::string &xy) {
    const auto &size = map_size(o.config.size);
    auto colon = xy.find(':');
    if (colon == xy.npos) throw std::invalid_argument("目标坐标格式为 X:Y");
    int x = int(number(xy.substr(0, colon), 0, size.width - 1, "目标 X"));
    int y = int(number(xy.substr(colon + 1), 0, size.height - 1, "目标 Y"));
    return y * size.width + x;
}
void parse_targets(Options &o, const std::string &text) {
    if (o.wonder || o.second) throw std::invalid_argument("坐标目标与奇观目标不能同时使用");
    for (std::size_t pos = 0;;) {
        auto comma = text.find(',', pos);
        const auto pair = text.substr(pos, comma - pos);
        auto plus = pair.find('+');
        TargetPlots entry{parse_plot(o, pair.substr(0, plus))};
        if (plus != pair.npos) entry.second = parse_plot(o, pair.substr(plus + 1));
        if (entry.first == entry.second) throw std::invalid_argument("两个目标坐标不能相同");
        if (!o.targets.empty() && (entry.second < 0) != (o.targets.front().second < 0))
            throw std::invalid_argument("同一批地图的目标数量必须一致");
        o.targets.push_back(entry);
        if (comma == text.npos) break;
        pos = comma + 1;
    }
}
void finish_plan(Options &o, const std::set<std::string> &used) {
    auto &p = o.plan;
    if (!p.games) throw std::invalid_argument("批量反查参数需要 --games");
    if (!o.with_starts()) throw std::invalid_argument("请用 --leader 或 --leaders 指定反查领袖");
    if (o.flex && !p.ais.empty()) throw std::invalid_argument("--flex 与 --ai-list 不能同时使用");
    if (used.contains("--leader") && used.contains("--leaders"))
        throw std::invalid_argument("--leader 与 --leaders 只能使用一项");
    if (p.leaders.empty()) p.leaders.push_back(o.start.leader);
    if (p.ais.empty()) {
        for (int delta : {0, -1, 1, -2, 2}) {
            if (delta && !o.flex) break;
            const int ai = o.start.ai + delta;
            if (o.valid_ai(ai)) p.ais.push_back(ai);
        }
    }
    if (p.cities.empty()) p.cities.push_back(o.start.minors);
    if (p.levels.empty()) p.levels.push_back(o.config.resources);
    if (p.starts.empty()) p.starts.push_back(o.config.start);
    if (p.ley.empty()) p.ley.push_back(o.config.ley);
    if (p.trials_per_map() > UINT64_MAX / o.count)
        throw std::invalid_argument("搜索规模超出计数范围，请缩小区间");
    if (o.monopoly_resource >= 0 && (p.pre_singletons > 1 || p.pre_monopolies > 1))
        throw std::invalid_argument("指定奢侈品后，天然孤品和垄断下限最多为 1");
    o.luxury_report = true;
    // 地图数少时，将剩余线程分配给同图的不同出生点组合。
    if (o.count < o.threads)
        p.workers = unsigned(std::min<std::uint64_t>(o.threads / o.count, p.trials_per_layer()));
}
// 六字段历史条件继承展示口径；八至十字段条件独立于展示设置。按范围编译，保留原序用于输出。
void parse_checks(Options &o, std::string_view text) {
    while (true) {
        if (o.checks.size() >= ResourceCheck::limit) throw std::invalid_argument("每组最多 32 条筛选条件");
        auto end = text.find(';');
        auto row = text.substr(0, end);
        std::array<std::string, 10> fields;
        unsigned count = 0;
        while (true) {
            auto split = row.find(':');
            if (count == fields.size() || row.empty() || !split)
                throw std::invalid_argument("筛选条件字段为空或过多");
            fields[count++] = row.substr(0, split);
            if (split == row.npos) break;
            row.remove_prefix(split + 1);
        }
        if (count != 6 && count < 8)
            throw std::invalid_argument("筛选条件格式：中心:起始环:结束环:指标:比较:数量[:地块:来源[:限定奢侈品[:改良上限]]]");
        const auto &[center, from, to, metric, op, value, surface, layer, target, budget] = fields;
        ResourceCheck c{};
        auto &r = c.range;
        if (center == "start" && o.with_starts()) r.center = CheckCenter::player;
        else if (center == "wonder" && o.wonder) r.center = CheckCenter::wonder;
        else if (center == "second" && o.second) r.center = CheckCenter::second;
        else if (center == "window" && o.local_window()) r.center = CheckCenter::window;
        else if (center == "world") r.center = CheckCenter::world;
        else throw std::invalid_argument("筛选条件所用的中心未启用，请检查出生点、奇观或逐格设置");
        int limit = center == "world" ? 0 : center == "window" ? 4 : 128;
        r.from = int(number(from, limit ? 1 : 0, limit, "筛选条件起始环"));
        r.radius = int(number(to, r.from, limit, "筛选条件结束环"));
        if (count == 6) {
            r.surface = o.water ? Surface::all : Surface::land;
            r.natural = o.natural;
        } else {
            o.explicit_checks = true;
            if (surface == "land") r.surface = Surface::land;
            else if (surface == "water") r.surface = Surface::water;
            else if (surface == "all") r.surface = Surface::all;
            else throw std::invalid_argument("地块范围仅支持 land、water 或 all");
            if (layer != "natural" && layer != "final") throw std::invalid_argument("资源来源仅支持 natural 或 final");
            r.natural = layer == "natural";
        }
        const auto &land = ResourceCheck::terrain_metrics;
        const auto kind = std::ranges::find(land, metric, &ResourceCheck::TerrainMetric::key);
        if (kind != std::end(land)) {
            if (r.surface != Surface::land || r.natural)
                throw std::invalid_argument("地形条件使用 land:final，不区分资源来源");
            c.metric = ResourceCheck::terrain_base - int(kind - std::begin(land));
        } else if (metric == "singletons" || metric == "monopolies") {
            if (count < 8) throw std::invalid_argument("孤品与垄断行需单独指定地块和资源来源");
            c.metric = metric == "singletons" ? ResourceCheck::singletons : ResourceCheck::monopolies;
            if (count >= 9 && target != "any") {
                c.luxury_id = int(number(target, 0, 53, "限定奢侈品"));
                if (resource_group(c.luxury_id) != 'L') throw std::invalid_argument("该行只能限定奢侈品");
            }
            if (count == 10) {
                if (c.metric != ResourceCheck::monopolies) throw std::invalid_argument("只有垄断行可指定改良上限");
                c.improvements = budget == "any" ? -1 : int(number(budget, 0, 6996, "每种改良上限"));
            }
            o.luxury_report = o.has_rare_check = true;
        } else {
            o.has_resource_check = true;
            c.metric = metric == "total" ? ResourceCheck::total : metric == "lux" ? ResourceCheck::lux
                     : metric == "same" ? ResourceCheck::same : metric == "strategic" ? ResourceCheck::strategic
                     : metric == "bonus" ? ResourceCheck::bonus : int(number(metric, 0, 53, "资源编号"));
        }
        if (count > 8 && !c.rare()) throw std::invalid_argument("仅孤品与垄断行可追加限定奢侈品或改良上限");
        if (c.metric >= 0 && resource_name(c.metric).empty()) throw std::invalid_argument("无效的资源编号");
        if (op == "ge") c.op = ResourceCheck::Op::ge;
        else if (op == "le") c.op = ResourceCheck::Op::le;
        else if (op == "eq") c.op = ResourceCheck::Op::eq;
        else throw std::invalid_argument("筛选条件仅支持 ge、le 或 eq");
        c.threshold = int(number(value, 0, c.rare() ? (c.luxury_id < 0 ? 28 : 1) : 6996, "筛选条件数量"));
        auto group = std::find_if(o.check_groups.begin(), o.check_groups.end(),
                                  [&](const CheckGroup &g) { return g.range == r && g.terrain == c.terrain(); });
        if (group == o.check_groups.end()) {
            o.check_groups.push_back({r, c.terrain(), {}});
            group = o.check_groups.end() - 1;
        }
        group->indices.push_back(unsigned(o.checks.size()));
        group->rare |= c.rare();
        o.has_luxury_check |= c.luxury();
        o.checks.push_back(c);
        if (end == text.npos) break;
        text.remove_prefix(end + 1);
    }
    if (!o.explicit_checks && o.checks.size() > 16) throw std::invalid_argument("旧格式每组最多 16 条条件");
    o.goods = true;
}
Options parse(const Args &args, bool preview = false, bool recipe = false, bool *gpu = nullptr) {
    Options o;
    const bool scan = args[1] == "scan", single = args[1] == "inspect";
    o.benchmark = args[1] == "bench";
    if (!scan && !single && !o.benchmark)
        throw std::invalid_argument("无法识别命令，请运行 seedlab --help");
    if (single) {
        if (args.size() < 3) throw std::invalid_argument("inspect 需要地图种子");
        o.first = parse_seed(args[2]);
    }
    if (scan) o.threads = std::clamp(std::thread::hardware_concurrency(), 1u, 64u);
    std::set<std::string> used;
    auto &c = o.config;
    auto &p = o.plan;
    bool reverse = false;
    std::string targets, preview_center, checks;
    for (std::size_t i = single ? 3 : 2; i < args.size(); ++i) {
        const std::string &k = args[i];
        if (!used.insert(k).second) throw std::invalid_argument("重复参数 " + k);
        auto value = [&]() -> const std::string & {
            if (++i >= args.size()) throw std::invalid_argument("参数缺少值 " + k);
            return args[i];
        };
        auto integer = [&](int l, int h) { return int(number(value(), l, h, k)); };
        auto file = [&]() {
            const auto &s = value();
            return std::filesystem::path(std::u8string(s.begin(), s.end()));
        };
        if (scan && gpu && k == "--backend") {
            const auto &mode = value();
            if (mode != "cpu" && mode != "gpu") throw std::invalid_argument("--backend 只能选 cpu 或 gpu");
            *gpu = mode == "gpu";
        } else if (k == "--map")
            c.script = parse_map_script(value());
        else if (k == "--size")
            c.size = integer(0, 5);
        else if (k == "--temperature")
            c.temperature = integer(1, 3);
        else if (k == "--age")
            c.world_age = integer(1, 3);
        else if (k == "--rainfall")
            c.rainfall = integer(1, 4);
        else if (k == "--sea")
            c.sea = integer(1, 3);
        else if (k == "--resources")
            c.resources = integer(1, 3);
        else if (k == "--start")
            c.start = integer(1, 3);
        else if (k == "--ley")
            c.ley = integer(0, 1);
        else if (k == "--exclude-wonders" || k == "--exclude-city-states") {
            const bool wonders = k == "--exclude-wonders";
            std::vector<int> ids;
            read_list(ids, value(), [&](const std::string &s) -> int {
                if (wonders) {
                    for (int id = 6; id <= 45; ++id)
                        if (!wonder_name(id).empty() && (wonder_name(id) == s || std::to_string(id) == s)) return id;
                    throw std::invalid_argument("未知自然奇观「" + s + "」");
                }
                const auto pool = city_state_pool();
                for (int i = 0; i < int(pool.size()); ++i)
                    if (pool[i].key == s || pool[i].name == s) return i;
                throw std::invalid_argument("未知城邦「" + s + "」");
            }, k);
            for (int id : ids) (wonders ? c.excluded_wonders : o.excluded_cities) |= 1ULL << id;
        } else if (k == "--leader")
            o.start.leader = leader_key(value());
        else if (scan && !preview && k == "--lock-player") {
            reverse = true;
            p.lock_player = true;
        } else if (scan && !preview && k == "--targets") {
            reverse = true;
            targets = value();
        } else if (scan && !preview &&
                 (k == "--games" || k == "--leaders" || k == "--prefer" || k == "--keep" ||
                  k == "--ai-list" || k == "--minor-list" || k == "--resource-list" ||
                  k == "--start-list" || k == "--ley-list" || k == "--pre-min-res" || k == "--pre-lux" ||
                  k == "--pre-singletons" || k == "--pre-monopolies")) {
            reverse = true;
            auto list = [&](auto &dest, int lo, int hi) {
                read_list(
                    dest, value(), [&](const std::string &v) { return int(number(v, lo, hi, k)); }, k);
            };
            if (k == "--games")
                p.games = integer(1, 100000);
            else if (k == "--leaders") {
                const auto &names = value();
                if (names == "all") {
                    for (const auto &l : leader_pool()) p.leaders.emplace_back(l.key);
                } else
                    read_list(p.leaders, names, leader_key, k);
                o.start.leader = p.leaders.front();
            } else if (k == "--ai-list")
                list(p.ais, 1, 19);
            else if (k == "--minor-list")
                list(p.cities, 0, 24);
            else if (k == "--resource-list")
                list(p.levels, 1, 3);
            else if (k == "--start-list")
                list(p.starts, 1, 3);
            else if (k == "--ley-list")
                list(p.ley, 0, 1);
            else if (k == "--pre-min-res")
                p.pre_total = integer(0, 6996);
            else if (k == "--pre-lux")
                p.pre_lux = integer(0, 6996);
            else if (k == "--pre-singletons")
                p.pre_singletons = integer(0, 28);
            else if (k == "--pre-monopolies")
                p.pre_monopolies = integer(0, 28);
            else if (k == "--keep") {
                const auto &n = value();
                p.keep = n == "all" ? -1 : n == "leader" ? 0 : int(number(n, 1, 10, k));
            } else {
                p.prefer = value();
                if (p.prefer != "distance" && p.prefer != "goods" && p.prefer != "luxury" &&
                    p.prefer != "singletons" && p.prefer != "monopolies" && p.prefer != "city-gap")
                    throw std::invalid_argument("未知反查排序方式 " + p.prefer);
            }
        } else if (k == "--game")
            o.start.game_seed = integer(INT32_MIN, INT32_MAX);
        else if (k == "--ai")
            o.start.ai = integer(1, 19);
        else if (k == "--minors")
            o.start.minors = integer(0, 24);
        else if (!o.benchmark && k == "--natural")
            o.natural = true;
        else if (scan && k == "--flex")
            o.flex = true;
        else if (scan && k == "--max-distance")
            o.max_distance = integer(0, 128);
        else if (scan && k == "--second-distance")
            o.second_distance = integer(0, 128);
        else if (scan && k == "--min-city-gap")
            o.min_city_gap = integer(0, 128);
        else if (preview && k == "--center-plot")
            preview_center = value();
        else if (scan && k == "--around") {
            const auto &center = value();
            if (center == "plot") o.window = WindowCenter::plot;
            else if (center == "settle") o.window = WindowCenter::settle;
            else if (center == "start" || center == "wonder") o.around_start = center == "start";
            else throw std::invalid_argument("--around 只能选 start、wonder、plot 或 settle");
        } else if (scan && !preview && !recipe && k == "--report") {
            const auto &mode = value();
            if (mode != "auto" && mode != "full") throw std::invalid_argument("--report 只能选 auto 或 full");
            o.auto_report = mode == "auto";
        } else if (k == "--goods")
            o.goods = true;
        else if (!single && k == "--count")
            o.count = number(value(), 1, 1LL << 32, k);
        else if (!single && k == "--first")
            o.first = parse_seed(value());
        else if (!single && k == "--threads")
            o.threads = integer(1, 128);
#ifdef SEEDLAB_ENABLE_PROFILING
        else if ((o.benchmark || scan) && k == "--profile")
            o.profile = true;
#endif
        else if (o.benchmark && k == "--warmup")
            o.warmup = integer(0, 10000);
        else if (!o.benchmark && k == "--water")
            o.water = o.goods = true;
        else if (!o.benchmark && k == "--radius") {
            o.radius = integer(1, 128);
            o.goods = true;
        } else if (!o.benchmark && k == "--from") {
            o.from = integer(1, 128);
            o.goods = true;
        } else if (!o.benchmark && k == "--wonder")
            o.wonder = integer(6, 45);
        else if (scan && k == "--second")
            o.second = integer(6, 45);
        else if (scan && k == "--max-gap")
            o.max_gap = integer(1, 128);
        else if (scan && k == "--hills")
            o.hills = integer(0, 24);
        else if (scan && k == "--forest")
            o.forest = integer(0, 24);
        else if (scan && k == "--both")
            o.both = integer(0, 24);
        else if (scan && k == "--lux") {
            o.lux = integer(0, 6996);
            o.goods = true;
        } else if (scan && k == "--cluster-radius") {
            o.cluster_radius = integer(1, 128);
        } else if (scan && !preview && k == "--cluster-singletons") {
            o.cluster_singletons = integer(1, 28);
            o.goods = o.luxury_report = true;
        } else if (scan && !preview && (k == "--continent-singletons" || k == "--min-continents")) {
            if (k == "--continent-singletons") o.continent_singletons = integer(1, 28);
            else o.min_continents = integer(1, 6);
            o.goods = o.luxury_report = true;
        } else if (scan && (k == "--singletons" || k == "--monopolies")) {
            auto &minimum = k == "--singletons" ? o.singletons : o.monopolies;
            minimum = integer(0, 28);
            o.goods = o.luxury_report = true;
        } else if (!o.benchmark && k == "--max-improvements") {
            const auto &limit = value();
            o.max_improvements = limit == "any" ? -1 : int(number(limit, 0, 6996, k));
            o.goods = o.luxury_report = true;
        } else if (scan && (k == "--monopoly-resource" || k == "--report-luxury")) {
            o.monopoly_resource = integer(0, 53);
            if (resource_group(o.monopoly_resource) != 'L')
                throw std::invalid_argument(k + " 只能选择奢侈品资源");
            o.goods = o.luxury_report = true;
        } else if (scan && k == "--horses") {
            o.horses = integer(0, 6996);
            o.goods = true;
        } else if (scan && !preview && !recipe && k == "--checks") {
            checks = value();
        } else if (scan && !preview && !recipe && k == "--hemisphere") {
            const auto &side = value();
            if (side != "north" && side != "south") throw std::invalid_argument("出生半球只能选 north 或 south");
            o.hemisphere = side == "south" ? -1 : 1;
        } else if (scan && !preview && !recipe && k == "--same-resource") {
            o.same_resource = integer(1, 6996);
            o.goods = true;
        } else if (scan && k == "--min-res") {
            o.minimum = integer(0, 6996);
            o.goods = true;
        } else if (scan && k == "--resource") {
            o.resource = integer(0, 53);
            o.goods = true;
        } else if (scan && k == "--min")
            o.required = integer(1, 6996);
        else if (scan && k == "--csv") {
            o.csv = file();
            if (o.csv.empty()) throw std::invalid_argument("结果文件名不能为空");
        } else if (scan && !preview && k == "--seed-list") {
            if (used.contains("--seeds")) throw std::invalid_argument("不能同时指定两种种子清单");
            const auto &list = value();
            std::size_t pos = 0;
            while (true) {
                auto comma = list.find(',', pos);
                o.seeds.push_back(parse_seed(list.substr(pos, comma - pos)));
                if (comma == list.npos) break;
                pos = comma + 1;
            }
        } else if (scan && k == "--seeds") {
            if (used.contains("--seed-list")) throw std::invalid_argument("不能同时指定两种种子清单");
            o.seeds = read_seeds(file());
        } else
            throw std::invalid_argument("当前命令不支持参数 " + k);
    }
    if (used.contains("--center-plot")) o.preview_center = parse_plot(o, preview_center);
    if (o.hemisphere && !o.with_starts()) throw std::invalid_argument("出生半球需要 --leader");
    if (used.contains("--checks")) parse_checks(o, checks);
    if (o.local_window()) {
        if (reverse || recipe || preview || o.continent_singletons || o.cluster_singletons)
            throw std::invalid_argument("逐格资源中心仅用于手动筛选，不与大陆分布或孤品集中区混用");
        if (o.radius > 4) throw std::invalid_argument("逐格资源中心支持第 1 至第 4 环");
        o.goods = true;
    }
    if (o.with_starts()) {
        if (o.start.ai < 0) o.start.ai = map_size(c.size).ai;
        if (o.start.minors < 0) o.start.minors = map_size(c.size).minors;
        if (!used.contains("--around")) o.around_start = true;
        o.goods = true;
    } else {
        if (used.contains("--around") && !o.local_window()) throw std::invalid_argument("--around 需要 --leader");
        for (auto key : {"--game", "--ai", "--minors", "--exclude-city-states", "--flex", "--natural", "--max-distance",
                         "--second-distance", "--min-city-gap"})
            if (used.contains(key)) throw std::invalid_argument(std::string(key) + " 需要 --leader");
    }
    if (used.contains("--min-continents") && !o.continent_singletons)
        throw std::invalid_argument("请同时指定 --continent-singletons 每洲孤品下限");
    if (!preview && used.contains("--cluster-radius") && !o.cluster_singletons)
        throw std::invalid_argument("请同时指定 --cluster-singletons 区域孤品下限");
    if ((o.continent_singletons || o.cluster_singletons) && (o.with_starts() || reverse))
        throw std::invalid_argument("大陆孤品分布仅用于普通找图，请先找图再反查出生点");
    if (single && o.goods) o.luxury_report = true;
    // 反查预筛和排名可以限定品种，但不能向独立条件行额外添加一个垄断下限。
    if (used.contains("--report-luxury") && (!reverse || used.contains("--monopoly-resource") || o.singletons || o.monopolies))
        throw std::invalid_argument("--report-luxury 仅用于反查统计，不与旧的孤品或垄断条件混用");
    if (used.contains("--monopoly-resource")) {
        if (o.singletons > 1 || o.monopolies > 1)
            throw std::invalid_argument("只查一种奢侈品时，孤品和垄断下限最多为 1 种");
        if (!o.singletons && !o.monopolies) o.monopolies = 1;
    }
    // 等所有门槛（含限定奢侈品的隐式下限）解析完再决定计算终点。旧任务不改变表头。
    if (used.contains("--report")) {
        if (o.with_starts() || reverse) throw std::invalid_argument("--report 仅用于普通找图");
        o.luxury_report = !o.auto_report || o.filters_luxury();
        o.goods = o.luxury_report || used.contains("--goods") || o.filters_resources() || o.local_window();
    }
    if (used.contains("--targets")) parse_targets(o, targets);
    if (scan && !o.wonder) {
        if (o.whole_map()) {
            if (!preview && !recipe && o.checks.empty() && !o.filters_resources() && !o.filters_luxury())
                throw std::invalid_argument("请选择主奇观、领袖或设置全图资源、孤品或垄断条件");
            if (used.contains("--from") || used.contains("--radius"))
                throw std::invalid_argument("全图查询不设环数，请指定 --wonder 或 --leader");
        } else if (!o.around_start && !o.local_window() && !preview)
            throw std::invalid_argument("--around wonder 需要 --wonder");
        if (o.targets.empty() && (o.max_distance >= 0 || used.contains("--min-city-gap")))
            throw std::invalid_argument("距离条件需要 --wonder 或 --targets");
        for (auto key : {"--second", "--hills", "--forest", "--both"})
            if (used.contains(key)) throw std::invalid_argument(std::string(key) + " 需要 --wonder");
    }
    if (o.second_distance >= 0 && !o.second && o.target(0).second < 0)
        throw std::invalid_argument("--second-distance 需要第二个目标");
    for (int id : {o.wonder, o.second})
        if (id && wonder_name(id).empty()) throw std::invalid_argument("无效的奇观编号");
    if (o.second && o.second == o.wonder) throw std::invalid_argument("两个奇观不能相同");
    if (o.max_gap && !o.second) throw std::invalid_argument("--max-gap 需要 --second");
    if (o.from > o.radius) throw std::invalid_argument("起始环不得超过结束环");
    if (o.resource >= 0 && resource_name(o.resource).empty()) throw std::invalid_argument("无效的资源编号");
    if (used.contains("--min") && o.resource < 0) throw std::invalid_argument("--min 需要 --resource");
    if (!o.seeds.empty()) {
        if (o.count || used.contains("--first"))
            throw std::invalid_argument("种子清单和连续区间只能选择一种");
        o.count = o.seeds.size();
    }
    if (!single && !o.count) throw std::invalid_argument("请指定 --count 或种子清单");
    if (o.targets.size() > 1 && o.targets.size() != o.count)
        throw std::invalid_argument("请指定一组共用坐标，或按顺序为每张图指定目标");
    if (reverse) finish_plan(o, used);
    if (p.prefer == "city-gap" && !o.wonder && o.targets.empty())
        throw std::invalid_argument("按城邦间距排序需要主奇观或目标坐标");
    for (int id : {o.wonder, o.second})
        if (id && (c.excluded_wonders & (1ULL << id)))
            throw std::invalid_argument("目标奇观已被排除：" + std::string(wonder_name(id)));
    const int max_cities = reverse ? *std::ranges::max_element(p.cities) : o.start.minors;
    if (max_cities > int(city_state_pool().size()) - std::popcount(o.excluded_cities))
        throw std::invalid_argument("可用城邦少于请求数量，请扩大城邦池或减少城邦数");
    o.threads = unsigned(std::min<std::uint64_t>(o.threads, single ? 1 : o.count));
    return o;
}
#ifndef SEEDLAB_GPU_STANDALONE
int run(const Args &args) {
    if (args.size() == 2 && args[1] == "--version") {
        std::cout << "v" SEEDLAB_VERSION "\n";
        return 0;
    }
    if (args.size() < 2 || args[1] == "--help" || args[1] == "help") {
        std::cout << help;
#ifdef SEEDLAB_GPU_WEB
        std::cout << "  scan --backend cpu|gpu  默认 CPU；强制 GPU 仅支持连续普通扫描，失败直接报错\n";
#endif
#ifdef SEEDLAB_ENABLE_PROFILING
        std::cout << "  bench / scan --profile  将分阶段独占耗时汇总为 JSON，写入标准错误流\n";
#endif
        return 0;
    }
    if (args[1] == "list" && args.size() == 2) {
        std::cout << "地图类型\n";
        for (const auto &map : map_scripts()) std::cout << map.key << ' ' << map.name << '\n';
        std::cout << "地图尺寸（编号 名称 宽×高 默认随机AI 默认城邦）\n";
        for (const auto &s : map_sizes())
            std::cout << s.id << ' ' << s.name << ' ' << s.width << "×" << s.height << ' ' << s.ai << ' '
                      << s.minors << '\n';
        std::cout << "城邦（键 名称 类别）\n";
        for (const auto &city : city_state_pool())
            std::cout << city.key << ' ' << city.name << ' ' << city.category << '\n';
        std::cout << "自然奇观\n";
        for (int id = 6; id <= 45; ++id)
            if (!wonder_name(id).empty()) std::cout << id << ' ' << wonder_name(id) << '\n';
        std::cout << "资源（B 加成，L 奢侈，S 战略，Y 地脉仅参与生成）\n";
        for (int id = 0; id <= 54; ++id)
            if (resource_group(id))
                std::cout << id << ' ' << resource_group(id) << ' ' << resource_name(id) << '\n';
        std::cout << "领袖（键名也可省略 LEADER_ 前缀）\n";
        for (const auto &l : leader_pool())
            std::cout << l.key << ' ' << l.name << " / " << l.civilization_name << '\n';
        return 0;
    }
    if (args[1] == "plan") {
        if (args.size() != 3 && !(args.size() == 4 && args[3] == "--check"))
            throw std::invalid_argument("用法：seedlab plan 方案.txt [--check]");
        const auto &file = args[2];
        std::ifstream input(std::filesystem::path(std::u8string(file.begin(), file.end())), std::ios::binary);
        if (!input) throw std::invalid_argument("无法打开方案");
        std::string text(recipe_limit + 1, 0);
        input.read(text.data(), text.size());
        if (input.bad()) throw std::invalid_argument("读取方案失败");
        text.resize(input.gcount());
        auto plan = compile_recipe(text);
        if (args.size() == 4) {
            std::cout << plan.summary << '\n';
            return 0;
        }
        return batch(plan.options);
    }
    if (args[1] == "serve") {
        if (args.size() == 2) return run_server(8765);
#if defined(_WIN32) || defined(__APPLE__)
        if (args.size() == 3 && args[2] == "--open") return run_server(0, true);
#endif
        if ((args.size() != 4 && args.size() != 6) || args[2] != "--port" ||
            (args.size() == 6 && args[4] != "--discovery-port"))
            throw std::invalid_argument("serve 用法：seedlab serve [--port 8765|auto [--discovery-port 端口]]");
        const auto port = args[3] == "auto" ? 0 : number(args[3], 1, 65535, "--port");
        const auto stats = args.size() == 6 ? number(args[5], 1, 65535, "--discovery-port") : 0;
        if (port && port == stats) throw std::invalid_argument("统计服务与主服务不能共用端口");
        return run_server(static_cast<unsigned short>(port), false, static_cast<unsigned short>(stats));
    }
    bool gpu = false;
    auto options = parse(args, false, false, &gpu);
    if (gpu) {
#ifdef SEEDLAB_GPU_WEB
        return gpu_scan(options);
#else
        throw std::invalid_argument("此版本仅支持 CPU");
#endif
    }
    if (args[1] == "inspect") {
        inspect(options);
        return 0;
    }
    return batch(options);
}
#endif
} // 匿名命名空间
#ifdef SEEDLAB_GPU_STANDALONE
Options parse_scan_command(int argc, char **argv) {
    return parse(arguments(argc, argv));
}
#endif
Options parse_scan_options(const std::vector<std::string> &args, bool preview, bool recipe) {
    return parse(args, preview, recipe);
}
} // 命名空间 seedlab::cli
#ifndef SEEDLAB_GPU_STANDALONE
int main(int argc, char **argv) {
#ifdef _WIN32
    const auto previous = GetConsoleOutputCP();
    if (previous) SetConsoleOutputCP(CP_UTF8);
#endif
    int result = 2;
    try {
        result = seedlab::cli::run(seedlab::cli::arguments(argc, argv));
    } catch (const std::exception &e) {
        std::cerr << "错误：" << e.what() << '\n';
    }
    std::cout.flush();
#ifdef _WIN32
    if (previous) SetConsoleOutputCP(previous);
#endif
    return result;
}
#endif
