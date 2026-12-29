#include "recipe.hpp"
#include "rules.hpp"
#include <algorithm>
#include <charconv>
#include <map>
#include <sstream>
#include <stdexcept>

namespace seedlab::cli {
namespace {
using Text = std::string_view;
std::string trim(Text s) {
    auto begin = s.find_first_not_of(" \r\n\t");
    if (begin == Text::npos) return {};
    return std::string(s.substr(begin, s.find_last_not_of(" \r\n\t") - begin + 1));
}
struct Fields {
    std::map<std::string, std::string> rows;
    explicit Fields(Text text) {
        if (text.size() > recipe_limit) throw std::invalid_argument("方案不能超过 128 KiB");
        if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
        if (text.find('\0') != Text::npos) throw std::invalid_argument("方案不能包含空字符");
        bool version = false;
        while (!text.empty()) {
            auto pos = text.find('\n');
            const auto line = trim(text.substr(0, pos));
            text = pos == Text::npos ? Text{} : text.substr(pos + 1);
            if (line.empty()) continue;
            if (!version) {
                if (line != "SeedLab/1") throw std::invalid_argument("首行应为 SeedLab/1，请检查方案版本");
                version = true;
                continue;
            }
            const auto eq = line.find('=');
            if (eq == Text::npos) throw std::invalid_argument("每行应为 字段 = 值，收到「" + line + "」");
            auto key = trim(Text(line).substr(0, eq)), value = trim(Text(line).substr(eq + 1));
            if (key.empty() || value.empty())
                throw std::invalid_argument("字段和值不能为空「" + line + "」");
            if (!rows.emplace(key, value).second) throw std::invalid_argument("重复字段「" + key + "」");
        }
        if (!version) throw std::invalid_argument("请粘贴完整的 SeedLab/1 方案");
    }
    std::string take(const std::string &key) {
        auto item = rows.extract(key);
        if (item.empty()) throw std::invalid_argument("方案缺少「" + key + "」");
        return std::move(item.mapped());
    }
};
int bounded(const std::string &s, int lo, int hi, const std::string &field) {
    int v = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size() || v < lo || v > hi)
        throw std::invalid_argument(field + " 需要 " + std::to_string(lo) + " 到 " + std::to_string(hi) +
                                    " 的整数");
    return v;
}
int choice(const std::string &s, std::initializer_list<Text> values, const std::string &field) {
    auto it = std::find(values.begin(), values.end(), s);
    if (it == values.end()) throw std::invalid_argument(field + " 不支持「" + s + "」");
    return int(it - values.begin());
}
template <class Convert> std::string convert_list(Text s, Convert convert) {
    std::string result;
    for (;;) {
        auto pos = s.find(',');
        auto part = trim(s.substr(0, pos));
        if (part.empty()) throw std::invalid_argument("列表中有空值");
        if (!result.empty()) result += ',';
        result += convert(part);
        if (pos == Text::npos) break;
        s.remove_prefix(pos + 1);
    }
    return result;
}
} // 匿名命名空间

Recipe compile_recipe(std::string_view text) {
    Fields f(text);
    const auto name = f.take("名称"), note = f.take("说明");
    if (name.size() > 180 || note.size() > 1200) throw std::invalid_argument("方案名称或说明过长");
    const auto map = f.take("地图"), size_name = f.take("尺寸"), seeds = f.take("地图种子");
    const auto temp = f.take("气温"), age = f.take("世界年龄"), rain = f.take("降雨量"),
               sea = f.take("海平面");
    const auto resources = f.take("资源"), starts = f.take("起始位置"), ley = f.take("秘密结社");
    const auto first = f.take("主奇观"), second = f.take("第二奇观");
    const auto leaders = f.take("玩家"), water = f.take("水上资源"), budget = f.take("每种改良上限");
    const auto filter = f.take("条件"), score = f.take("评分");
    const auto company = f.take("垄断与公司");
    const auto manual = f.rows.contains("实机备注") ? f.take("实机备注") : "";
    if (f.take("规则集") != "风云变幻" || f.take("对手") != "随机")
        throw std::invalid_argument("当前引擎仅支持风云变幻、随机对手");
    const auto wonder_pool = f.take("奇观池");
    const auto city_pool = f.rows.contains("城邦池") ? f.take("城邦池") : "随机";
    const auto sizes = map_sizes();
    const auto size =
        std::find_if(sizes.begin(), sizes.end(), [&](auto &s) { return s.name == size_name; });
    if (size == sizes.end()) throw std::invalid_argument("未知地图尺寸「" + size_name + "」");
    const bool opening = leaders != "不计算";
    const auto scope = f.rows.contains("搜索对象") ? f.take("搜索对象") : "地图";
    const auto window = choice(scope, {"地图", "全部可坐城格", "全部地块"}, "搜索对象");
    if (window && opening)
        throw std::invalid_argument("全图逐格搜索要求 玩家 = 不计算；请先找图，再按命中中心查出生点");
    if (!window && (f.rows.contains("中心条件") || f.rows.contains("中心最小间距")))
        throw std::invalid_argument("中心条件和中心最小间距需要 搜索对象 = 全部可坐城格 或 全部地块");
    const auto center_filter = window && f.rows.contains("中心条件") ? f.take("中心条件") : "";
    const bool companies = choice(company, {"关闭", "开启"}, "垄断与公司");
    std::vector<std::string> args{"seedlab", "scan", "--map", map, "--size", std::to_string(size->id)};
    auto add = [&](std::string key, std::string value) {
        args.push_back(std::move(key));
        args.push_back(std::move(value));
    };
    auto pool = [&](Text value, const std::string &flag) {
        if (value == "随机") return;
        if (!value.starts_with("排除:")) throw std::invalid_argument("候选池应写随机或排除:名称,名称");
        add(flag, convert_list(value.substr(Text("排除:").size()), [](const auto &s) { return s; }));
    };
    pool(wonder_pool, "--exclude-wonders");
    pool(city_pool, "--exclude-city-states");
    // 不从方案接收命令行、进程或路径。字段只能作为指定参数的值使用。
    auto interval = [&](const std::string &value, bool game) {
        auto at = value.find('+');
        add(game ? "--game" : "--first", trim(Text(value).substr(0, at)));
        add(game ? "--games" : "--count", at == Text::npos ? "1" : trim(Text(value).substr(at + 1)));
    };
    if (seeds.find(',') == Text::npos)
        interval(seeds, false);
    else
        add("--seed-list", convert_list(seeds, [](auto &s) { return s; }));
    add("--temperature", std::to_string(1 + choice(temp, {"炎热", "标准", "寒冷"}, "气温")));
    add("--age", std::to_string(1 + choice(age, {"新世界", "标准", "古老"}, "世界年龄")));
    add("--rainfall", std::to_string(1 + choice(rain, {"干旱", "标准", "潮湿", "随机"}, "降雨量")));
    add("--sea", std::to_string(1 + choice(sea, {"低", "标准", "高"}, "海平面")));
    auto layers = [&](const std::string &key, const std::string &s, std::initializer_list<Text> names,
                      int lo) {
        if (!opening && s.find(',') != Text::npos)
            throw std::invalid_argument("只找图时资源、起始位置和秘密结社各选一项");
        add(key,
            convert_list(s, [&](auto &item) { return std::to_string(lo + choice(item, names, key)); }));
    };
    layers(opening ? "--resource-list" : "--resources", resources, {"稀少", "标准", "丰富"}, 1);
    layers(opening ? "--start-list" : "--start", starts, {"平衡", "标准", "传奇"}, 1);
    layers(opening ? "--ley-list" : "--ley", ley, {"关闭", "开启"}, 0);
    auto wonder = [&](const std::string &key, const std::string &value) {
        if (value == "无") return;
        for (int id = 6; id <= 45; ++id)
            if (wonder_name(id) == value) return add(key, std::to_string(id));
        throw std::invalid_argument("未知自然奇观「" + value + "」");
    };
    wonder("--wonder", first);
    wonder("--second", second);
    if (choice(water, {"排除", "计入"}, "水上资源")) args.push_back("--water");
    add("--max-improvements",
        budget == "不限" ? "any" : std::to_string(bounded(budget, 0, 6996, "改良上限")));
    std::ostringstream summary;
    summary << name << "\n"
            << note << "\n风云变幻 · " << map << " · " << size_name << " · " << temp << " · " << age
            << " · " << rain << " · " << sea << "海平面\n资源 " << resources << " · 起始位置 " << starts
            << " · 秘密结社（地脉）" << ley << "\n随机对手 · 奇观池 " << wonder_pool
            << " · 必须出现的奇观 " << first;
    if (second != "无") summary << "、" << second;
    summary << "\n水上资源 " << water << " · 每种改良上限 " << budget << " · 垄断与公司 " << company
            << "（实机设置）\n地图种子 " << (seeds.size() > 120 ? "见方案清单" : seeds);
    if (opening) {
        const auto games = f.take("游戏种子"), ai = f.take("随机AI"), cities = f.take("城邦"),
                   keep = f.take("每图保留");
        interval(games, true);
        add("--leaders", leaders == "全部固定领袖" ? "all" : convert_list(leaders, [](const auto &s) {
                if (s == "随机") return std::string("RANDOM");
                return std::string(find_leader(s).key);
            }));
        add("--ai-list", convert_list(ai, [&](auto &s) {
                return std::to_string(bounded(s, 1, size->max_ai, "随机AI"));
            }));
        add("--minor-list", convert_list(cities, [&](auto &s) {
                return std::to_string(bounded(s, 0, size->max_minors, "城邦"));
            }));
        add("--keep", keep == "全部"       ? "all"
                      : keep == "每位领袖" ? "leader"
                                           : std::to_string(bounded(keep, 1, 10, "每图保留")));
        summary << " · 游戏种子 " << games << "\n玩家 " << leaders << " · 随机 AI " << ai << " · 城邦 "
                << cities << " · 城邦池 " << city_pool << " · 每图保留 " << keep;
    } else
        summary << " · 只找图，跳过开局";
    auto o = parse_scan_options(args, false, true);
    if (window) {
        o.window = window == 1 ? WindowCenter::settle : WindowCenter::plot;
        const auto keep = f.rows.contains("每图保留") ? f.take("每图保留") : "1";
        o.site_keep = keep == "全部" ? 0 : bounded(keep, 1, 6996, "每图保留");
        if (f.rows.contains("中心最小间距"))
            o.site_spacing = bounded(f.take("中心最小间距"), 0, 128, "中心最小间距");
        summary << "\n逐格搜索 · " << scope << " · 每图保留 " << keep << " · 最小间距 " << o.site_spacing
                << " 格\n中心条件  " << (center_filter.empty() ? "true" : center_filter);
        if (!o.site_keep) summary << "\n每个保留中心单独写入一行，大批量任务建议限制保留数量。";
    }
    if (!manual.empty()) summary << "\n实机备注（不参与模拟）  " << manual;
    if (!f.rows.empty())
        throw std::invalid_argument("未知或本模式不适用的字段「" + f.rows.begin()->first + "」");
    if (o.seeds.size() > 10000) throw std::invalid_argument("地图清单最多 10000 个种子");
    o.goods = true;
    o.luxury_report = companies;
    o.program = std::make_shared<const rules::Program>(o, filter, score, center_filter);
    for (const auto &field : o.program->fields)
        if (!companies && field.metric == rules::Metric::monopolies)
            throw std::invalid_argument("查询可垄断种数时，请开启垄断与公司");
    summary << "\n条件  " << filter << "\n评分  " << score << "\n共 " << o.count << " 张地图";
    if (opening)
        summary << "，每张至多 " << o.plan.trials_per_map() << " 组，合计至多 "
                << o.count * o.plan.trials_per_map() << " 组开局";
    return {std::move(o), summary.str()};
}
} // 命名空间 seedlab::cli
