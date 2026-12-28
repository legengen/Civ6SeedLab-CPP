#pragma once
#include "device.hpp"
#include "internal.hpp"
namespace lakes {
inline Tables make_tables(int temp) {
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
    jumps(table.ridge, Plates);
    for (int x = -160; x <= 160; ++x) {
        for (int y = -64; y <= 64; ++y) {
            if (!x && !y) continue;
            const double v = .866025 * y;
            const double p[] = {.5 * x + v, double(x), .5 * x - v, -.5 * x - v, double(-x), -.5 * x - v};
            table.directions[(x + 160) * 129 + y + 64] = B(1 + (std::max_element(p, p + 6) - p));
        }
    }
    const bool hot = temp == 1, cold = temp == 3;
    const double limits[] = {.8 + (hot ? .05 : 0),
                             .65 + (hot    ? .1
                                    : cold ? -.1 * 1.5
                                           : 0),
                             .1 - (hot || cold ? .05 : 0), .2,
                             hot    ? .6
                             : cold ? .4
                                    : .5};
    for (int y = 0; y < H; ++y) {
        double base = std::abs(H / 2 - y) / double(H / 2);
        for (int k = 0; k < 5; ++k) {
            int &v = table.zones[y][k];
            while (v < 256 && std::clamp(base + (128 - v) / 1275., 0., 1.) >= limits[k]) ++v;
        }
    }
    return table;
}

// 两端均在设备上生成跳跃结果，独立用 CPU 逐抽复核。
template <class Run> void verify_jumps(Run run) {
    std::array<U, Large + 1 + Sites> states;
    for (U seed : {0u, 1u, 0xffffffffu, 0x80000000u, 0x7fffffffu, 190000u}) {
        run(seed, states);
        seedlab::Random serial{seed};
        for (int i = 0; i <= Large; ++i) {
            if (states[i] != serial.state) throw std::runtime_error("分形抽数偏移不一致");
            serial.next(256);
        }
        serial = {seed};
        for (int i = 0; i < Sites; ++i) {
            if (states[Large + 1 + i] != serial.state) throw std::runtime_error("山脊抽数偏移不一致");
            for (int j = 0; j < Plates; ++j) serial.next(3);
        }
    }
}
} // 命名空间 lakes
