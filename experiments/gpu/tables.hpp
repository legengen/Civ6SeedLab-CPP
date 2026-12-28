#pragma once
#include "plan.hpp"
namespace mapgpu {
inline Tables make_tables(const seedlab::Config &cfg) {
    Tables table{};
    // 每种跨度用状态 0 和 1 的差构造仿射系数，按下标直接定位；不在设备上重复求幂。
    auto jumps = [](auto &array, int step) {
        seedlab::Random zero{0}, one{1};
        for (auto &pair : array) {
            pair = {one.state - zero.state, zero.state};
            zero.skip(step);
            one.skip(step);
        }
    };
    jumps(table.draws, 1);
    jumps(table.blocks, JumpBlock);
    table.plan = make_plan(cfg);
#ifdef SEEDLAB_METAL
    // 与 CPU 的 NEON 山脊共用距离和方向。把方向编码成修正表的位移量。
    const auto &ridge = seedlab::ridge_distances();
    static_assert(std::size(table.slopes) == std::tuple_size_v<decltype(ridge.dist)>);
    for (std::size_t i = 0; i < ridge.dist.size(); ++i)
        table.slopes[i] = ridge.dist[i] | (ridge.dirs[i] << 10);
#else
    const auto &dirs = seedlab::Field::bearings;
    static_assert(std::size(table.directions) == seedlab::Field::bearings.size());
    std::transform(dirs.begin(), dirs.end(), table.directions, [](int dir) { return B(dir + 1); });
#endif
    const auto &size = seedlab::map_size(cfg.size);
    const int h = size.height;
    if (table.plan.entry == Basin) {
        const seedlab::InlandBasin basin(size.width, h);
        for (int i = 0; i < size.width * h; ++i) {
            const int x = i % size.width, y = i / size.width;
            const int u = x - basin.left, v = y - basin.bottom;
            const bool local = u >= 0 && v >= 0 && u < basin.width && v < basin.height;
            table.basin[i] = short(basin.interior(x, y) ? -2 : local ? v * basin.width + u : -1);
        }
    }
    for (int temp = 1; temp <= 3; ++temp)
        for (int y = 0; y < h; ++y) {
            auto z = seedlab::MapGenerator::latitude(h, y, temp, table.plan.primordial);
            auto &row = table.zones[temp - 1][y];
            row[0] = z.snow;
            row[1] = z.tundra;
            row[2] = z.grass;
            row[3] = z.bottom;
            row[4] = z.top;
        }
    return table;
}

// 两端均在设备上生成跳跃结果，独立用 CPU 逐抽复核。
template <class Run> void verify_jumps(Run run) {
    std::array<U, OpenField + 1 + Sites> states;
    for (U seed : {0u, 1u, 0xffffffffu, 0x80000000u, 0x7fffffffu, 190000u}) {
        run(seed, states);
        seedlab::Random serial{seed};
        for (int i = 0; i <= OpenField; ++i) {
            if (states[i] != serial.state) throw std::runtime_error("分形抽数偏移不一致");
            serial.next(256);
        }
        serial = {seed};
        for (int i = 0; i < Sites; ++i) {
            if (states[OpenField + 1 + i] != serial.state) throw std::runtime_error("山脊抽数偏移不一致");
            for (int j = 0; j < MaxPlates; ++j) serial.next(3);
        }
    }
}
} // 命名空间 mapgpu
