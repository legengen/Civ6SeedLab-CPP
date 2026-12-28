#pragma once
#include "generator.hpp"

namespace seedlab {
// 高地直接合成海拔，不走通常的两层构造。分位数与山脊参数只在此处定义。
struct HighlandsRecipe {
    static constexpr int height = 32, hill = 43, peak = 75, lake = 85, pass = 85;
    static constexpr int plates = 4, ridge = 1, weight = 2;
    static constexpr int terrain_grain = 5, lake_grain = 3, pass_grain = 5;
};
struct InlandRecipe {
    static constexpr int cutoff = 60;
    static MapGenerator::Relief relief(int age) { return {double(age), 7 - age, 10, 1, 13 + age}; }
};

enum class LayerBlend { below, separated, add, remove };
struct LayerRecipe {
    struct Band {
        int height, grain, cutoff;
        LayerBlend blend;
    };
    std::array<Band, 3> bands;
    MapGenerator::Relief relief;
};
// mod 是脚本已经算好的海平面偏移。随机脚本选中岛屿板块后会自己抽取 mod 和 age。
inline LayerRecipe layer_recipe(MapScript script, int mod, int age, bool shuffle = false) {
    using B = LayerBlend;
    using Band = LayerRecipe::Band;
    switch (script) {
    case MapScript::Lakes:
        // 千湖构造阶段固定局部年龄 1，外层年龄仍用于大陆边界。
        return {{Band{32, 3, 81 - mod, B::below}, Band{64, 4, 88 - mod, B::below},
                 Band{64, 5, 95 - mod, B::below}},
                {1, 5, 10, 5, 11}};
    case MapScript::Archipelago:
        return {{Band{32, 3, 75 + mod, B::add}, Band{64, 4, 85 + mod, B::separated},
                 Band{64, 5, 95 + mod, B::separated}},
                {1.25, 0, 5, 5, 8}};
    case MapScript::IslandPlates:
        return {{Band{64, 3, 65 + mod, B::add}, Band{64, 4, 95 + mod, B::add},
                 Band{64, 4, 90 + mod, B::remove}},
                {shuffle ? age : age + .25, 0, 5, 5, shuffle ? 0 : 2 + age * 2}};
    default:
        throw std::logic_error("地图没有固定三层造陆配方");
    }
}
} // 命名空间 seedlab
