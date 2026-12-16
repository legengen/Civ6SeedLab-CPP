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
} // 匿名命名空间
int main() {
    try {
        test_random();
        test_map();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
