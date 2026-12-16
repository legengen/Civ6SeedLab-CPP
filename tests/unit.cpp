#include "../src/internal.hpp"
#include <iostream>
#include <limits>

using namespace seedlab;
namespace {
void check(bool ok, const char *what) {
    if (!ok) throw std::runtime_error(what);
}
void test_random() {
    for (unsigned seed : {0u, 1u, 392215087u, 0xffffffffu, 0x80000000u}) {
        for (unsigned k : {0u, 1u, 2u, 13u, 9999u, 300884u}) {
            Random slow{seed}, fast{seed};
            for (unsigned j = 0; j < k; ++j) slow.next(1);
            fast.skip(k);
            check(slow.calls == fast.calls && slow.state == fast.state, "跳步后的随机数状态不符");
        }
    }
}
void test_map() {
    Engine e;
    const auto &m = e.generate(392215087);
    check(m.width == 106 && m.height == 66 && m.count() == 6996, "巨大图尺寸错误");
    check(m.distance(0, 105) == 1 && m.distance(0, 106) == 1 && m.distance(0, 65 * 106) == 65,
          "六角网格的接缝或极区错误");
    constexpr std::array<std::uint32_t, 13> expected{18752,  248547, 248601, 254390, 280030, 280073, 283705,
                                                     283972, 294299, 297390, 297509, 299658, 300884};
    check(m.calls == expected && m.state == 1240278267, "随机数检查点不符");
    check(m.wonders.size() == 7 && m.find(15) && !m.find(45), "奇观类型错误");
    const Wonder &p = *m.find(15);
    check(p.length == 2 && p.plots[0] == 4367 && p.plots[1] == 4368, "百内国家公园占格有误");
    auto r = e.rim(p);
    check(r.land == 8 && r.hills == 8 && r.woods == 5 && r.rainforest == 2 && r.wood_hills == 7,
          "山脚去重计数错误");
    // 保留整张地图的副本，跨种子复用后逐层核对。
    auto saved = m;
    const auto &enhanced = e.populate();
    check(enhanced.resource_state == 1721840629 && enhanced.resource_calls.back() == 324690,
          "资源阶段随机数不符");
    check(std::count_if(enhanced.resource.begin(), enhanced.resource.end(), [](int v) { return v >= 0; }) ==
              1605,
          "天然资源总数错误");
    check(std::count_if(enhanced.lowland.begin(), enhanced.lowland.end(), [](int v) { return v >= 0; }) ==
              138,
          "低地总数错误");
    check(e.populate().resource_state == 1721840629, "重复生成了资源");
    e.generate(std::numeric_limits<std::int32_t>::min());
    e.generate(392215087);
    check(m.resource.empty() && m.lowland.empty(), "遗留了上一张图的资源");
    check(m.land == saved.land && m.elevation == saved.elevation && m.biome == saved.biome &&
              m.feature == saved.feature && m.continent == saved.continent && m.rivers == saved.rivers &&
              m.wonder == saved.wonder && m.calls == expected,
          "不同种子的工作区相互污染");
    for (auto cfg : {Config{2}, Config{5, 0}, Config{4, 1, 4}, Config{3, 1, 2, 3, 0}}) {
        bool refused = false;
        try {
            Engine invalid(cfg);
        } catch (const std::invalid_argument &) {
            refused = true;
        }
        check(refused, "接受了无效地图参数");
    }
}
void test_starts() {
    check(leader_pool().size() == 77 && find_leader("彼得").key == "LEADER_PETER_GREAT" &&
              find_leader("victoria_alt").civilization == "ENGLAND",
          "领袖池或中文查找错误");
    Engine e({.resources = 1});
    StartConfig options{"QIN", 93300000, 13, 18};
    bool refused = false;
    try {
        e.predict_starts(options);
    } catch (const std::logic_error &) {
        refused = true;
    }
    check(refused, "未生成地图就预测了出生点");
    const auto &map = e.generate(392215087);
    StartTrace trace;
    auto a = e.predict_starts(options, &trace);
    const auto baseline = map.resource;
    check(a.player() == 4579 && a.player_ties == 2 && a.leaders.size() == 14 && a.seats.size() == 14 &&
              a.minor_starts.size() == 18,
          "老秦样本的席位或城邦错误");
    check(a.state == 2774251442u && a.calls == 20600 && trace.flags.size() == 6996 &&
              trace.minor_flags.size() == 6996,
          "开局阶段检查点错误");
    check(a.estimated_resource != baseline && !a.estimated_resource.empty(), "开局资源未单独调整");
    auto changed = e.predict_starts({"彼得", 0, 9, 0}, &trace);
    check(changed.leaders.size() == 10 && changed.minor_starts.empty() && trace.minor_flags.empty() &&
              trace.minor_fertility.empty(),
          "零城邦配置沿用了前次结果");
    auto b = e.predict_starts(options);
    check(map.resource == baseline && a.seats == b.seats && a.minor_starts == b.minor_starts &&
              a.estimated_resource == b.estimated_resource && a.state == b.state,
          "同图更换领袖后结果未复原");
    e.generate(42);
    check(a.player() == 4579 && a.estimated_resource == b.estimated_resource, "换图破坏了已返回的出生结果");
    Engine ocean({5, 1, 3, 2, 3, 3, 2, false});
    ocean.generate(12);
    auto sea = ocean.predict_starts({"QIN", 93300001, 11, 18});
    check(sea.ocean_start == 2975 && sea.land_starts.size() == 11 && sea.seats.size() == 12 &&
              sea.leaders[5].civilization == "MAORI" && sea.seats[5] == 2975 && sea.player() == 3435,
          "海洋席位没有放回名单原位");
    auto land = sea.seats;
    land.erase(land.begin() + 5);
    check(std::is_permutation(land.begin(), land.end(), sea.land_starts.begin()), "海洋席位挤掉了陆地起点");
    auto kupe = ocean.predict_starts({"KUPE", 93300000, 11, 18});
    check(kupe.player() == 2975 && kupe.player_ties == 0, "玩家海洋起点错误");
    for (auto bad : {StartConfig{"unknown"}, StartConfig{"QIN", 0, 0}, StartConfig{"QIN", 0, 20},
                     StartConfig{"QIN", 0, 2, 25}}) {
        refused = false;
        try {
            e.predict_starts(bad);
        } catch (const std::invalid_argument &) {
            refused = true;
        }
        check(refused, "接受了无效出生参数");
    }
}

// 两份首回合存档共用地图。主文明按玩家编号逐席检查，城邦只对比落点集合。
void test_saved_starts() {
    Engine engine({5, 1, 1, 3, 3, 2, 3, true});
    const auto &map = engine.generate(-480909390);
    auto verify = [&](StartConfig config, const Ints &seats, const Ints &minors, unsigned draws,
                      std::uint64_t expected_hash) {
        StartTrace trace;
        auto result = engine.predict_starts(config, &trace);
        check(result.seats == seats, "实机主文明席位不符");
        check(std::is_permutation(result.minor_starts.begin(), result.minor_starts.end(), minors.begin(),
                                  minors.end()), "实机城邦位置不符");
        Random rng{map.resource_state};
        rng.skip(draws);
        check(trace.prepared_state == rng.state, "出生准备阶段随机数消耗偏移");
        // 对实机资源编号逐格做 FNV-1a 摘要，无资源按字节 255 计，排除图层哨兵。
        check(int(result.estimated_resource.size()) >= map.count(), "开局资源层不完整");
        std::uint64_t hash = 14695981039346656037ull;
        for (int i = 0; i < map.count(); ++i)
            hash = (hash ^ static_cast<Byte>(result.estimated_resource[i])) * 1099511628211ull;
        check(hash == expected_hash, "首回合存档资源摘要不符");
    };
    verify({"T_ROOSEVELT", 93300555, 11, 21},
           {2061, 5217, 4597, 2647, 3997, 5987, 5181, 3097, 1768, 1818, 1701, 3616},
           {3172, 3899, 3291, 2708, 2938, 855, 5841, 1518, 2806, 4242, 5676, 6132, 3694, 6020, 1315,
            3214, 3748, 4152, 3773, 5133, 4299},
           44, 0xf6ce84a828a6dec2ull);
    verify({"MENELIK", 93300000, 11, 18},
           {1819, 3997, 5987, 3616, 1701, 4916, 2061, 5217, 1652, 5181, 3214, 2647},
           {4698, 5841, 3773, 3748, 3172, 3291, 3899, 2708, 855, 1237, 2992, 4242, 2806, 4152, 5676,
            6132, 3694, 6020},
           42, 0x8151f58fd7b23b5eull);

    // 同一实例跨种子复用，防止上张地图的连通状态残留。
    for (auto [temperature, seed, expected] : {std::array{2, 689394851, 3764}, std::array{3, 1513322861, 3540}}) {
        Engine peter({3, temperature, 1, 3, 2, 3, 3, true});
        peter.generate(42);
        peter.predict_starts({"PETER", 93300000, 7, 12});
        peter.generate(seed);
        check(peter.predict_starts({"PETER", 93300000, 7, 12}).player() == expected, "彼得实机起点不符");
    }
}
} // 匿名命名空间
int main() {
    try {
        test_random();
        test_map();
        test_starts();
        test_saved_starts();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
