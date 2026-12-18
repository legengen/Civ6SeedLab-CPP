#include "internal.hpp"

namespace seedlab {
namespace {
constexpr int paine_id = 15;
TileYield terrain_yield(int biome, int elevation) {
    constexpr int food[] = {1, 1, 2, 1, 0, 1, 0};
    return {food[biome], (biome == 3) + (elevation == 1), biome == 1};
}
// 对应风云变幻的 Feature_AdjacentYields，按本项目的奇观编号索引。
// 百内只翻倍基础地形一次，不在这个按相邻占格累加的表中。
constexpr auto adjacent_yields = [] {
    std::array<TileYield, 46> a{};
    a[10] = {0, 0, 0, 0, 0, 1};
    a[11] = {0, 0, 0, 2};
    a[12] = {2};
    a[14] = {0, 0, 1, 0, 1};
    a[16] = {0, 0, 0, 1, 1};
    a[17] = {1, 0, 1, 1};
    a[19] = {1, 0, 0, 0, 1};
    a[20] = {0, 1};
    a[21] = {0, 0, 0, 0, 1};
    a[22] = {0, 0, 0, 0, 2, 2};
    a[23] = {0, 0, 1, 0, 0, 2};
    a[26] = {0, 0, 0, 0, 1};
    a[27] = {0, 0, 0, 1, 0, 1};
    a[37] = {0, 1, 0, 0, 0, 1};
    a[41] = {0, 1};
    a[43] = {0, 0, 0, 5};
    a[45] = {0, 0, 3, 0, 2};
    return a;
}();
constexpr auto wonder_yields = [] {
    std::array<TileYield, 46> a{};
    a[6] = {3, 0, 0, 2};
    a[7] = {2, 0, 3, 0, 3};
    a[8] = {0, 0, 0, 1, 0, 5};
    a[9] = {0, 0, 0, 0, 2, 2};
    a[13] = {2, 0, 0, 0, 2};
    a[18] = {3, 1, 0, 0, 1};
    a[24] = {0, 2, 0, 1};
    a[25] = {0, 1, 2, 0, 2};
    a[28] = {1, 1, 0, 0, 0, 2};
    a[36] = {1, 2, 0, 1};
    a[38] = {0, 1, 0, 0, 3};
    a[42] = {0, 0, 4, 1, 1};
    a[44] = {0, 0, 0, 4, 0, 4};
    return a;
}();
constexpr auto resource_yields = [] {
    std::array<TileYield, 55> a{};
    for (int i : {0, 1, 5, 6, 7, 9, 16, 24, 33, 42, 44}) a[i][0] = 1;
    for (int i : {10, 27, 28, 53}) a[i][0] = 2;
    for (int i : {4, 8, 17, 19, 32, 42, 44, 50}) a[i][1] = 1;
    a[41][1] = a[46][1] = 2;
    a[45][1] = 3;
    for (int i : {16, 17, 19, 24, 32, 33, 50}) a[i][2] = 1;
    for (int i : {2, 3, 52}) a[i][2] = 2;
    for (int i : {11, 13, 14, 26, 31}) a[i][2] = 3;
    for (int i : {22, 29, 40, 43, 51}) a[i][3] = 1;
    for (int i : {12, 20, 21, 25, 49}) a[i][4] = 1;
    for (int i : {15, 18, 23, 30}) a[i][5] = 1;
    return a;
}();
void add(TileYield &to, const TileYield &amount) {
    for (std::size_t j = 0; j < to.size(); ++j) to[j] += amount[j];
}
} // 匿名命名空间

TileYield wonder_bonus(int id, int biome, int elevation, int contacts) {
    if (contacts <= 0) return {};
    if (id == paine_id) return terrain_yield(biome, elevation);
    auto bonus = adjacent_yields.at(id);
    for (int &v : bonus) v *= contacts;
    return bonus;
}

TileYield TileInfo::yields(int resource, bool visible_only) const {
    TileYield result = base;
    if (resource >= 0 && resource < int(resource_yields.size()) &&
        !(visible_only && resource_group(resource) == 'S'))
        add(result, resource_yields[resource]);
    return result;
}
bool Map::can_settle(int i) const {
    return land[i] && !wonder[i] && !impassable(*this, i) && feature[i] != 1 && feature[i] != 8;
}
TileInfo Engine::tile_info(int i) const {
    const auto &m = impl->map;
    if (i < 0 || i >= m.count() || m.resource.empty())
        throw std::logic_error("请在天然资源生成后查询有效地块");
    TileInfo t;
    const int b = m.biome[i], f = m.feature[i], w = m.wonder[i];
    t.fresh = fresh_water(i);
    t.river = m.wet[i];
    // 仅静态地貌资格，不假设其他玩家已经建立城市。绿洲的 Settlement 为 0。
    t.settle = m.can_settle(i);
    bool paine = false;
    for (int k = 0; k < 6; ++k) {
        int j = impl->links[i][k];
        if (j == impl->off) continue;
        t.neighbors[k] = m.wonder[j];
        paine |= m.wonder[j] == paine_id;
        if (m.land[i] && !m.land[j]) {
            t.by_lake |= m.lake[j] != 0;
            t.coastal |= !m.lake[j];
        }
    }
    if (w) {
        t.base = wonder_yields[w];
        return t;
    }
    if (m.elevation[i] == 2 || f == 1 || f == 3) return t;
    t.base = terrain_yield(b, m.elevation[i]);
    if (paine) add(t.base, t.base);
    for (int id : t.neighbors)
        if (id) add(t.base, adjacent_yields[id]);
    // 三种泛滥平原共用一个地貌编号，只有沙漠上的一类加粮。
    if (f == 2 && b == 4) t.base[0] += 2;
    if (f == 4 || f == 5 || f == 7) ++t.base[0];
    if (f == 6 || f == 7) ++t.base[1];
    if (f == 8) add(t.base, {3, 0, 1});
    if (f == 9) ++t.base[3];
    return t;
}
} // 命名空间 seedlab
