// 地图拓扑由编译变体固定，脚本造陆策略和构造参数由批次或种子给出。
GPU_CONST int W = GRID_WIDTH, H = GRID_HEIGHT, N = W * H, Continents = GRID_CONTINENTS;
GPU_CONST int ClimateDraws = GRID_WRAP ? Large : OpenField;
static_assert(N <= Capacity && Continents <= MaxContinents);
GPU_FN U advance(U state, Jump step) {
    return step.a * state + step.b;
}
// 动态板块数按 256 抽分块，两个仿射变换即可定位随机流中的任意采样点。
GPU_FN U jump(U state, GPU_DEVICE const Tables *table, int n) {
    return advance(advance(state, table->blocks[n / JumpBlock]), table->draws[n % JumpBlock]);
}
GPU_FN int draw(GPU_PRIVATE U &state, int bound) {
    state = state * 1103515245u + 12345u;
    return ((state >> 16) * bound) >> 16;
}
GPU_FN int distanceHex(int x, int y) {
    return max(max(abs(x), abs(y)), abs(x + y));
}

// 仅校验模式调用。保留完整 32 位状态，不能只比较缩放结果或高 16 位。
GPU_KERNEL void probeDraws(GPU_DEVICE U *states GPU_BUFFER(0), GPU_DEVICE const Tables *table GPU_BUFFER(1),
                           GPU_VALUE(U, seed, 2) GPU_IDS) {
    const int t = int(GPU_LANE);
    const int i = GPU_GRID.x * Threads + t;
    if (i <= OpenField) states[i] = advance(seed, table->draws[i]);
    if (i < Sites) states[OpenField + 1 + i] = jump(seed, table, i * MaxPlates);
}

GPU_FN void beginClimate(GPU_DEVICE Work &m, GPU_DEVICE const Tables *table, U state) {
    m.temperature = table->plan.temperature ? table->plan.temperature : 1 + draw(state, 3);
    m.base[0] = state;
    const int fields = table->plan.radial ? 2 : 3;
    for (int k = 1; k <= fields; ++k) m.base[k] = advance(m.base[k - 1], table->draws[ClimateDraws]);
}

// 抽中心的次数取决于碰撞，不能假设每个中心只用固定的几个随机数。每张图由一个线程串行抽中心。
GPU_KERNEL void prepare(GPU_DEVICE Work *work GPU_BUFFER(0), GPU_DEVICE const Tables *table GPU_BUFFER(1),
                        GPU_VALUE(U, first, 2), GPU_VALUE(int, count, 3),
                        GPU_DEVICE Snapshot *out GPU_BUFFER(4) GPU_IDS) {
    const int t = int(GPU_LANE);
    const int j = GPU_GRID.x * Threads + t;
    if (j >= count) return;
    GPU_DEVICE auto &m = work[j];
    GPU_DEVICE auto &result = out[j];
    const GPU_DEVICE auto &plan = table->plan;
    const bool plateau = plan.entry == Plateau;
    U state, calls;
    if (plan.entry == Land) {
        state = result.inputState;
        calls = result.calls[0];
        m.relief = result.relief;
    } else {
        state = first + j;
        calls = 0;
        result.attempts = result.landCount = result.largest = 0;
        m.relief = plan.relief;
        if (plan.entry == Basin) {
            m.oceanGrain = 1 + draw(state, 2);
            m.base[0] = state;
            state = advance(state, table->draws[OpenField]);
            calls = 1 + OpenField;
        } else {
            for (int k = 0; k < 3; ++k) {
                const int step = plateau ? OpenSmall : plan.layers[k].height == 32 ? Small : Large;
                m.base[k] = state;
                state = advance(state, table->draws[step]);
                calls += step;
            }
        }
        result.calls[0] = calls;
    }
    if (!plateau) {
        for (int k = 3; k < 5; ++k) {
            m.base[k] = state;
            state = advance(state, table->draws[ClimateDraws]);
            calls += ClimateDraws;
        }
    }
    const int h = plateau ? 32 : 64;
    const int plates = m.relief.plates;
    for (int f = 0; f < (plateau ? 1 : 2); ++f) {
        auto centers = m.centers[f];
        for (int i = 0; i < plates; ++i) {
            int y = draw(state, h), x = draw(state, 2 * h) - (y >> 1);
            const bool biasRoll = draw(state, 7) >= 3;
            const int bias = biasRoll ? draw(state, 7) - 3 : 0;
            const int dir = draw(state, 6);
            const bool forceRoll = draw(state, 8) >= 4;
            const int force = forceRoll ? draw(state, 8) - 4 : 0;
            calls += 5 + biasRoll + forceRoll;
            for (int k = 0; k < i;) {
                if (distanceHex(centers[k].x - x, centers[k].y - y) < 7) {
                    x = draw(state, 2 * h);
                    y = draw(state, h);
                    calls += 2;
                    k = 0;
                } else
                    ++k;
            }
#ifdef SEEDLAB_METAL
            // 同列的共享几何表连续读取。每个方向的偏置为 [-7,7]，加 8 后用四位保存；
            // 第 0 项是零向量，第 1～6 项是原版方向。正反方向强度相反。
            const int start = ((x + (y >> 1) + 127) * 2 + (y & 1)) * 128 + 64 - y;
            const U shifts = U(8 + bias) * 0x1111111u - (U(force) << (4 * (dir + 1))) +
                             (U(force) << (4 * ((dir + 3) % 6 + 1)));
            centers[i] = Center{x, y, start, shifts};
#else
            centers[i] = Center{x, y, bias, dir, force};
#endif
        }
        m.ridgeStart[f] = state;
        // 有噪声山脊的采样点逐板块抽一次。无噪声山脊只抽中心。
        if (GRID_WRAP && !plateau) {
            state = jump(state, table, Sites * plates);
            calls += Sites * plates;
        }
    }
    m.ridgeCalls = calls;
    m.ridgeEnd = state;
}

// 细化时每对列先写偶列的高/2个中点，再写奇列的高+1个样本。序号是原串行流中的位置。
// 分形边界与地图边界可以不同：高地地形是开放场，气候却横向环绕；内海底图每轮重置四边。
template <int Height, int Initial, int Wrap = GRID_WRAP, int Polar = 0>
GPU_FN void fillField(GPU_LOCAL B *z, GPU_DEVICE B *out, const GPU_DEVICE Tables *table, U base, int t) {
    constexpr int width = Height * 2, stride = Height + 1;
    for (int i = t; i < (width + 1) * stride; i += Threads) z[i] = 0;
    barrier();
    constexpr int rows = Height / Initial + 1;
    for (int i = t; i < (width / Initial + !Wrap) * rows; i += Threads)
        z[(i / rows * stride + i % rows) * Initial] = advance(base, table->draws[i + 1]) >> 24;
    barrier();
#pragma unroll
    for (int s = Initial / 2, span = 128; s; s >>= 1, span >>= 1) {
        // 环绕模式最后一轮之后不能再复制：右边界的奇数行仍然为零。
        if (Wrap && t < stride) z[width * stride + t] = z[t];
        if (Polar) {
            if (t < stride) z[t] = z[width * stride + t] = 0;
            if (t > 0 && t < width) z[t * stride] = z[t * stride + Height] = 0;
        }
        barrier();
        const int mid = Height / (2 * s), perPair = 3 * mid + 1;
        const int prior = (width / (2 * s) + !Wrap) * (mid + 1);
        for (int i = t; i < width / (2 * s) * perPair + (Wrap ? 0 : mid); i += Threads) {
            const int r = i % perPair;
            const int x = (2 * (i / perPair) + (r >= mid)) * s;
            const int y = (r < mid ? 2 * r + 1 : r - mid) * s;
            const int p = x * stride + y, dx = (x & s) * stride, dy = y & s;
            const int mean = (z[p - dx - dy] + z[p - dx + dy] + z[p + dx - dy] + z[p + dx + dy]) >> 2;
            const U noise = advance(base, table->draws[prior + i + 1]) >> 16;
            const int value = mean + int((noise * span) >> 16) - span / 2;
            z[p] = min(255, max(0, value));
        }
        barrier();
    }
    for (int i = t; i < (width + 1) * stride; i += Threads) out[i] = z[i];
}
GPU_FN int quant(GPU_LOCAL atomic_int *hist, int area, int pct) {
    if (pct == 0) return 0;
    int left = (area * (pct + 1) - 1) / 100;
    for (int i = 0; i < 254; ++i)
        if ((left -= load(hist + i)) < 0) return i;
    return 254;
}
GPU_FN int fieldIndex(int slot, int climate, int entry) {
    if (climate) return slot;
    if (entry == Land) return slot + 3;
    if (entry == Basin && slot) return slot + 2;
    return slot;
}
GPU_KERNEL void fields(GPU_DEVICE Work *work GPU_BUFFER(0), GPU_DEVICE const Tables *table GPU_BUFFER(1),
                       GPU_VALUE(int, climate, 2) GPU_IDS) {
    const int t = int(GPU_LANE);
    GPU_SHARED B z[129 * 65];
    GPU_DEVICE auto &m = work[GPU_GRID.y];
    int k = fieldIndex(GPU_GRID.x, climate, table->plan.entry);
    GPU_DEVICE B *dest = m.noise[k].z;
    const U seed = m.base[k];
    GPU_SHARED atomic_int hist[256];
    if (climate || k >= 3)
        fillField<64, 8>(z, dest, table, seed, t);
    else if (table->plan.entry == Basin) {
        if (m.oceanGrain == 1)
            fillField<64, 32, 0, 1>(z, dest, table, seed, t);
        else
            fillField<64, 16, 0, 1>(z, dest, table, seed, t);
    } else if (table->plan.entry == Plateau) {
        if (table->plan.layers[k].grain == 3)
            fillField<32, 4, 0>(z, dest, table, seed, t);
        else
            fillField<32, 1, 0>(z, dest, table, seed, t);
        // 山口的 85 分位必须在叠加山脊之前计算，判断时却使用山脊后的样本。
        if (k == 2) {
            store(hist + t, 0);
            barrier();
            for (int i = t; i < Sites / 4; i += Threads) add(&hist[z[i + i / 32]], 1);
            barrier();
            if (!t) m.cut[2][0] = quant(hist, Sites / 4, table->plan.layers[2].cutoff);
        }
    } else if (table->plan.layers[k].height == 32)
        fillField<32, 4>(z, dest, table, seed, t);
    else if (table->plan.layers[k].grain == 3)
        fillField<64, 8>(z, dest, table, seed, t);
    else if (table->plan.layers[k].grain == 4)
        fillField<64, 4>(z, dest, table, seed, t);
    else
        fillField<64, 2>(z, dest, table, seed, t);
}
GPU_KERNEL void ridges(GPU_DEVICE Work *work GPU_BUFFER(0),
                       GPU_DEVICE const Tables *table GPU_BUFFER(1) GPU_IDS) {
    const int t = int(GPU_LANE);
    GPU_DEVICE auto &m = work[GPU_GRID.y];
    const int f = GPU_GRID.z, i = GPU_GRID.x * Threads + t;
    const bool plateau = table->plan.entry == Plateau;
    const int height = plateau ? 32 : 64;
#ifdef SEEDLAB_METAL
    // 同列八个点复用板块中心。一点仍有自己的起始随机状态，不能拿相邻格的抽数续算。
    const int first = i * RidgeSpan, y = first % height, x = first / height;
    const int plates = m.relief.plates;
    const bool noise = GRID_WRAP && !plateau;
    constexpr int parts = RidgeSpan / 4;
    uint4 state[parts];
    int4 lo[parts], hi[parts];
#pragma unroll
    for (int a = 0; a < parts; ++a) {
        const int j = first + 4 * a;
        if (noise)
            state[a] = uint4(jump(m.ridgeStart[f], table, j * plates),
                             jump(m.ridgeStart[f], table, (j + 1) * plates),
                             jump(m.ridgeStart[f], table, (j + 2) * plates),
                             jump(m.ridgeStart[f], table, (j + 3) * plates));
        lo[a] = hi[a] = int4(1000000);
    }
#pragma unroll 4
    for (int k = 0; k < plates; ++k) {
        const GPU_DEVICE auto &s = m.centers[f][k];
#pragma unroll
        for (int a = 0; a < parts; ++a) {
            const int j = s.start - x * 256 + y + 4 * a;
            const uint4 info(table->slopes[j], table->slopes[j + 1], table->slopes[j + 2], table->slopes[j + 3]);
            int4 d = int4(info & 255u);
            if (noise) {
                // 等价于四路 draw(state, 3)，逐板块推进，不跳过任何一次噪声。
                state[a] = state[a] * 1103515245u + 12345u;
                d += int4((uint4(s.corrections) >> (info >> 8u)) & 15u) + int4(((state[a] >> 16u) * 3u) >> 16u);
            }
            hi[a] = min(hi[a], max(lo[a], d));
            lo[a] = min(lo[a], d);
        }
    }
    const int rw = m.relief.ridge, fw = m.relief.weight;
#pragma unroll
    for (int a = 0; a < parts; ++a) {
        if (noise) {
            lo[a] = max(int4(9), lo[a]) - 8;
            hi[a] = max(int4(9), hi[a]) - 8;
        }
        GPU_DEVICE B *z = m.noise[plateau ? 2 : 3 + f].z + x * (height + 1) + y + 4 * a;
        const int4 value = (rw * (255 * lo[a] / hi[a]) + fw * int4(z[0], z[1], z[2], z[3])) / (rw + fw);
        z[0] = value.x;
        z[1] = value.y;
        z[2] = value.z;
        z[3] = value.w;
    }
#else
    const int y = i % height, x = i / height;
    const int plates = m.relief.plates;
    U state = GRID_WRAP && !plateau ? jump(m.ridgeStart[f], table, i * plates) : 0;
    int lo = 1000000, hi = 1000000;
    for (int k = 0; k < plates; ++k) {
        const GPU_DEVICE auto &s = m.centers[f][k];
        int dx = s.x - (x - (y >> 1)), dy = s.y - y;
        int d = distanceHex(dx, dy);
        if (GRID_WRAP && !plateau) {
            const int dir = int(table->directions[(dx + 160) * 129 + dy + 64]) - 1;
            const int adjust = dir == s.dir ? -s.strength : dir == (s.dir + 3) % 6 ? s.strength : 0;
            d = max(1, d + s.bias + draw(state, 3) + adjust);
        }
        hi = min(hi, max(lo, d));
        lo = min(lo, d);
    }
    GPU_DEVICE B &z = m.noise[plateau ? 2 : 3 + f].z[x * (height + 1) + y];
    const int rw = m.relief.ridge, fw = m.relief.weight;
    z = (rw * (255 * lo / hi) + fw * z) / (rw + fw);
#endif
}

GPU_KERNEL void sampleFields(GPU_DEVICE Work *work GPU_BUFFER(0), GPU_VALUE(int, climate, 1),
                             GPU_DEVICE const Tables *table GPU_BUFFER(2) GPU_IDS) {
    const int t = int(GPU_LANE);
    GPU_DEVICE auto &m = work[GPU_GRID.y];
    const int k = fieldIndex(GPU_GRID.x, climate, table->plan.entry);
    const GPU_DEVICE B *z = m.noise[k].z;
    const int h = (climate || k >= 3) ? 64 : table->plan.layers[k].height, s = h + 1, area = 2 * h * h;
    GPU_SHARED atomic_int hist[256];
    store(hist + t, 0);
    barrier();
    // 分位数只计内部采样点；插值却必须读取末行和最右侧的样本。
    // 第三个气候场只用插值，高地山口的阈值也已在叠加山脊前取好。
    if (k != 2 || (!climate && table->plan.entry != Plateau))
        for (int i = t; i < area; i += Threads) add(&hist[z[i + i / h]], 1);
    const bool basin = !climate && table->plan.entry == Basin && k == 0;
    const int gw = basin ? table->plan.localWidth : W, gh = basin ? table->plan.localHeight : H;
    for (int i = t; i < gw * gh; i += Threads) {
        int x = (2000 * h / gw) * (i % gw), y = (1000 * h / gh) * (i / gw);
        int p = x / 1000 * s + y / 1000, u = x % 1000, v = y % 1000;
        m.samples[k][i] = (((1000 - u) * z[p] + u * z[p + s]) * (1000 - v) +
                           ((1000 - u) * z[p + 1] + u * z[p + 1 + s]) * v) /
                          1000000;
    }
    barrier();
    if (climate) {
        const int temp = m.temperature;
        const int pct = k           ? (temp == 2 ? 50 : 44) - 6 * table->plan.primordial
                        : temp == 1 ? 59
                        : temp == 3 ? 91
                                    : 75;
        if (!t && k < 2) m.cut[k][0] = quant(hist, area, pct);
    } else if (k < 3) {
        const bool plateau = table->plan.entry == Plateau;
        if (!t && !(plateau && k == 2)) m.cut[k][0] = quant(hist, area, table->plan.layers[k].cutoff);
        if (plateau && k == 0 && t == 1) m.cut[0][1] = quant(hist, area, m.relief.summit);
    } else if (k == 3 && t < 5) {
        m.cut[k][t] = quant(hist, area, m.relief.hills[t]);
    } else if (k == 4 && t < (m.relief.islands ? 6 : 2)) {
        const int pct[] = {m.relief.hills[4], m.relief.summit, 100, 99, 97, 95};
        m.cut[k][t] = quant(hist, area, pct[t]);
    }
}

template <typename T> GPU_FN bool adjacent(T v, int i, int target) {
    const int x = i % W, y = i / W;
    const int left = x ? i - 1 : i + W - 1, right = x + 1 < W ? i + 1 : i - W + 1;
    const int slant = (y & 1) ? right : left;
    const bool west = GRID_WRAP || x, east = GRID_WRAP || x + 1 < W;
    const bool diagonal = y & 1 ? east : west;
#ifdef SEEDLAB_METAL
    // 环绕图的中间行六邻都合法，合并六次比较，避免按格短路造成的线程分歧。
    if (GRID_WRAP && y && y + 1 < H)
        return (v[left] == target) | (v[right] == target) | (v[i - W] == target) | (v[i + W] == target) |
               (v[slant - W] == target) | (v[slant + W] == target);
#endif
    return (west && v[left] == target) || (east && v[right] == target) ||
           (y && (v[i - W] == target || (diagonal && v[slant - W] == target))) ||
           (y + 1 < H && (v[i + W] == target || (diagonal && v[slant + W] == target)));
}
GPU_FN int seamCost(GPU_LOCAL atomic_int *values, int x, int length, int radius) {
    int sum = 0;
    for (int k = -radius; k <= radius; ++k) sum += load(values + (x + k + length) % length);
    return sum * 256 + x; // 同分取最小下标
}
// 条件抽数按列优先。每个线程组投票记录 32 格，再对各组的命中数做前缀和。
struct Selection {
    U bits[Threads];
    int offsets[Threads], totals[Threads / 32], count;
    GPU_FN void record(int j, bool take) GPU_LOCAL {
        const U mask = ballot(take, j);
        if (!(j & 31)) bits[j >> 5] = mask;
    }
    // 每线程可有多个命中。仅在调用方完成上一次读取后复用 totals。
    GPU_FN int inclusive(int n, int t) GPU_LOCAL {
        const int lane = t & 31, warp = t >> 5;
        int sum = prefixSum(n, lane);
        if (lane == 31) totals[warp] = sum;
        barrier();
        for (int k = 0; k < warp; ++k) sum += totals[k];
        return sum;
    }
    GPU_FN void scan(int t) GPU_LOCAL {
        barrier();

        const int n = t < (N + 31) / 32 ? int_popcount(bits[t]) : 0;
        const int sum = inclusive(n, t);
        offsets[t] = sum - n;
        if (t == Threads - 1) count = sum;
        barrier();
    }
    GPU_FN int rank(int j) const GPU_LOCAL {
        const U mask = bits[j >> 5], flag = 1u << (j & 31);
        return mask & flag ? offsets[j >> 5] + int_popcount(mask & (flag - 1)) + 1 : 0;
    }
};
static_assert(N <= Threads * 32 && W + H <= Threads);
GPU_FN int tile(int j) {
    return j % H * W + j / H;
}

GPU_KERNEL void terrain(GPU_DEVICE Work *work GPU_BUFFER(0), GPU_DEVICE const Tables *table GPU_BUFFER(1),
                        GPU_DEVICE Snapshot *out GPU_BUFFER(2) GPU_IDS) {
    const int t = int(GPU_LANE);
    GPU_DEVICE auto &m = work[GPU_GRID.x];
    GPU_DEVICE auto &result = out[GPU_GRID.x];
    GPU_SHARED B bank[2][N + 2];
    GPU_SHARED atomic_int cols[W], rows[H], bestX, bestY;
    GPU_SHARED Selection selected;
    GPU_LOCAL B *land = bank[0];
    const GPU_DEVICE auto &plan = table->plan;
    if (!t) result.elevation[0] = result.elevation[N + 1] = result.land[N + 1] = 0;
    if (plan.entry == Plateau) {
        if (!t) {
            result.land[0] = 1;
            result.calls[1] = result.calls[2] = m.ridgeCalls;
            result.coastState = m.ridgeEnd;
        }
        for (int i = t; i < N; i += Threads) {
            const bool dry = m.samples[1][i] < m.cut[1][0];
            const int u = m.samples[0][i];
            result.land[i + 1] = dry;
            result.elevation[i + 1] = !dry ? 0
                                      : u >= m.cut[0][1] && m.samples[2][i] < m.cut[2][0]
                                          ? 2
                                          : u >= m.cut[0][0];
        }
        return;
    }
    if (plan.entry == Basin) {
        if (!t) land[0] = 1;
        for (int i = t; i < N; i += Threads) {
            const int p = table->basin[i];
            land[i + 1] = p == -1 || (p >= 0 && m.samples[0][p] < m.cut[0][0]);
        }
    } else if (plan.entry == Land) {
        for (int i = t; i <= N; i += Threads) land[i] = result.land[i];
    } else {
        if (!t) land[0] = 2;
        for (int i = t; i < N; i += Threads)
            land[i + 1] = plan.layers[0].blend == BelowSeparated ? m.samples[0][i] < m.cut[0][0]
                                                                 : m.samples[0][i] > m.cut[0][0];
    }
    barrier();
    for (int layer = 1; plan.entry == Layers && layer < 3; ++layer) {
        if (t < W) store(cols + t, 0);
        if (t < H) store(rows + t, 0);
        if (!t) {
            store(&bestX, 0x7fffffff);
            store(&bestY, 0x7fffffff);
        }
        barrier();
        for (int i = t; i < N; i += Threads)
            if (land[i + 1]) {
                add(&cols[i % W], 1);
                add(&rows[i / W], 1);
            }
        barrier();
        if (t < W) lower(&bestX, seamCost(cols, t, W, W / 10));
        if (t < H) lower(&bestY, seamCost(rows, t, H, H / 15));
        barrier();
        const int sx = load(&bestX) & 255, sy = load(&bestY) & 255;
        GPU_LOCAL B *next = bank[layer & 1];
        // 判定看平移前的零基格。平移从零基读，叠层在一基写；无平移时不覆盖末格。
        for (int j = t; j <= N; j += Threads) {
            const int i = j - 1;
            const int blend = plan.layers[layer].blend;
            const bool take = j &&
                              (blend == BelowSeparated ? m.samples[layer][i] < m.cut[layer][0]
                                                       : m.samples[layer][i] > m.cut[layer][0]) &&
                              (blend >= AddLand || (land[i] != 1 && !adjacent(land, i, 1)));
            const int source = sx || sy ? ((j / W + sy) % H) * W + (j + sx) % W : j;
            next[j] = take ? blend != RemoveLand : land[source];
        }
        barrier();
        land = next;
    }
    if (plan.entry == Layers) {
        for (int i = t; i <= N; i += Threads)
            if (i < N || plan.layers[0].blend != BelowSeparated) land[i] = land[i] != 0;
        barrier();
    }
    const GPU_DEVICE int *c = m.cut[3], *p = m.cut[4];
    // 构造岛须在第一次邻海查询前全部落地，额外记住哪些是新生岛。
    GPU_LOCAL B *island = bank[1]; // 仅 CPU 造陆的分形体会补岛，另一张平移表已可复用。
    if (m.relief.islands) {
        for (int i = t; i < N; i += Threads) {
            const int v = m.samples[4][i];
            island[i] = !land[i + 1] && (v == p[2] || v == p[3] || v == p[4] || v == p[5]);
            if (island[i]) land[i + 1] = 1;
        }
        barrier();
    }
    for (int i = t; i <= N; i += Threads) result.land[i] = land[i];
    for (int j = t; j < ((N + Threads - 1) / Threads) * Threads; j += Threads) {
        bool coast = false;
        if (j < N) {
            const int i = tile(j), u = m.samples[3][i], v = m.samples[4][i];
            int e = 0;
            if (m.relief.islands && island[i])
                e = v == p[2] ? 2 : v == p[3];
            else if (land[i + 1]) {
                if (v >= p[1] && u < c[4])
                    e = 2;
                else if (v >= p[0] || (u >= c[0] && u <= c[1]) || (u >= c[2] && u <= c[3]))
                    e = 1;
            }
            coast = e == 2 && adjacent(land, i, 0);
            result.elevation[i + 1] = e;
        }
        selected.record(j, coast);
    }
    selected.scan(t);
    for (int j = t; j < N; j += Threads) {
        const int r = selected.rank(j);
        if (r && ((advance(m.ridgeEnd, table->draws[r]) >> 16) * 10 >> 16) < 9)
            result.elevation[tile(j) + 1] = 1;
    }
    if (!t) {
        result.calls[1] = m.ridgeCalls;
        result.calls[2] = m.ridgeCalls + selected.count;
        result.coastState = advance(m.ridgeEnd, table->draws[selected.count]);
    }
}

// 从非空位图中取第 k 个 1，k 从零开始。每次二分只保留包含目标位的半区。
GPU_FN int selectBit(U bits, int k) {
    int pos = 0;
#pragma unroll
    for (int step = 16; step; step >>= 1) {
        int n = int_popcount(bits & ((1u << step) - 1));
        if (k >= n) {
            k -= n;
            pos += step;
            bits >>= step;
        }
    }
    return pos;
}

#ifdef SEEDLAB_METAL
GPU_FN U openBit(const GPU_LOCAL U *bits, int j) {
    return (bits[j >> 5] >> (j & 31)) & 1u;
}
#endif
// 按列收集非山陆格。抽取一个候选只删除对应位，不挪动其他候选，也不交换末项。
GPU_KERNEL void lonely(GPU_DEVICE Work *work GPU_BUFFER(0), GPU_DEVICE const Tables *table GPU_BUFFER(1),
                       GPU_DEVICE Snapshot *out GPU_BUFFER(2) GPU_IDS) {
    const int t = int(GPU_LANE);
    GPU_DEVICE auto &result = out[GPU_GRID.x];
    GPU_DEVICE auto &m = work[GPU_GRID.x];
    const int ratio = m.relief.ratio;
    if (!ratio) {
        if (!t) {
            const int draws = table->plan.directionDraw;
            result.calls[3] = result.calls[2] + draws;
            result.lonelyState = advance(result.coastState, table->draws[draws]);
            beginClimate(m, table, result.lonelyState);
        }
        return;
    }
    GPU_SHARED Selection pool;
#ifdef SEEDLAB_METAL
    // 候选位图每次抽取都删位；邻山位图只在放置成功时删位。两份都按列编码。
    GPU_SHARED U open[(N + 31) / 32];
#else
    GPU_SHARED B open[N];
#endif
    GPU_SHARED atomic_int land;
    if (!t) store(&land, 0);
    barrier();
    int n = 0;
#ifdef SEEDLAB_METAL
    for (int j = t; j < ((N + Threads - 1) / Threads) * Threads; j += Threads) {
        const int i = tile(j);
        const bool dry = j < N && result.land[i];
        n += dry;
        const U bits = ballot(dry && result.elevation[i] != 2, j);
        if (!(j & 31) && j < N) open[j >> 5] = pool.bits[j >> 5] = bits;
    }
    add(&land, n);
#else
    for (int i = t; i < N; i += Threads) {
        n += result.land[i];
        open[i] = result.land[i] && result.elevation[i] != 2;
    }
    add(&land, n);
    barrier();
    for (int j = t; j < ((N + Threads - 1) / Threads) * Threads; j += Threads)
        pool.record(j, j < N && open[tile(j)]);
#endif
    pool.scan(t);
    // 先按 1024 格分组，组内再按 32 格分字。维护两级右端点，删除只更新两个后缀。
    const int groupBase = pool.offsets[t & ~31];
    const int end = (t + 1 < Threads ? pool.offsets[t + 1] : pool.count) - groupBase;
    int groupEnd = t < Threads / 32 - 1 ? pool.offsets[(t + 1) * 32] : pool.count;
    barrier();
    pool.offsets[t] = end;
    barrier();
    if (t >= 32) return;
    U state = result.coastState;
    int need = max(0, load(&land) / ratio - (load(&land) - pool.count)) + 1;
    for (int remaining = pool.count; remaining && need; --remaining) {
        const int k = draw(state, remaining);
#ifdef SEEDLAB_METAL
        const int bucket = simd_min(groupEnd > k ? t : 32);
#else
        const int bucket = firstBit(ballot(groupEnd > k, t));
#endif
        const int before = broadcastLane(groupEnd, max(0, bucket - 1));
        groupEnd -= t >= bucket;
        const int relative = k - (bucket ? before : 0);
        const int wordEnd = pool.offsets[bucket * 32 + t];
#ifdef SEEDLAB_METAL
        const int word = simd_min(wordEnd > relative ? t : 32);
#else
        const int word = firstBit(ballot(wordEnd > relative, t));
#endif
        const int previous = broadcastLane(wordEnd, max(0, word - 1));
        pool.offsets[bucket * 32 + t] = wordEnd - (t >= word);
        syncLanes();
        const int j = bucket * 32 + word;
        const int rank = relative - (word ? previous : 0);
#ifdef SEEDLAB_METAL
        // 每个线程认领一个位，直接按字内前缀计数找第 rank 个 1。
        const U mask = pool.bits[j];
        const int bit = simd_min(int_popcount(mask & ((1u << t) - 1)) == rank && (mask & (1u << t)) ? t : 32);
        syncLanes();
#endif
        // 只有落点判定有依赖。由同一线程读写位图和邻山状态，其他线程负责按秩定位。
        if (!t) {
#ifndef SEEDLAB_METAL
            const int bit = selectBit(pool.bits[j], rank);
#endif
            pool.bits[j] &= ~(1u << bit);
            const int p = j * 32 + bit, i = tile(p);
#ifdef SEEDLAB_METAL
            // 列序的上下邻格相差 1，左右相差 H。仅中间行可放孤峰，先排除行端再读斜邻。
            const int left = p < H ? p + N - H : p - H, right = p >= N - H ? p + H - N : p + H;
            const int diag = (i / W) & 1 ? right : left;
            if (i >= W && i < N - W && (GRID_WRAP || (p >= H && p < N - H)) &&
                (openBit(open, left) & openBit(open, right) & openBit(open, p - 1) & openBit(open, p + 1) &
                 openBit(open, diag - 1) & openBit(open, diag + 1))) {
                open[j] &= ~(1u << bit);
#else
            if (i >= W && i < N - W && (GRID_WRAP || (i % W && i % W + 1 < W)) && !adjacent(open, i, 0)) {
                open[i] = 0;
#endif
                result.elevation[i] = 2;
                --need;
            }
        }
        need = broadcastLane(need, 0);
    }
    if (!t) {
        // 达标提前退出后仍须支付剩余抽数。整池的总跨度已知，直接从起点跳到终点。
        result.calls[3] = result.calls[2] + pool.count;
        result.lonelyState = advance(result.coastState, table->draws[pool.count]);
        beginClimate(m, table, result.lonelyState);
    }
}

GPU_KERNEL void climate(GPU_DEVICE Work *work GPU_BUFFER(0), GPU_DEVICE const Tables *table GPU_BUFFER(1),
                        GPU_DEVICE Snapshot *out GPU_BUFFER(2) GPU_IDS) {
    const int t = int(GPU_LANE);
    GPU_DEVICE auto &m = work[GPU_GRID.x];
    GPU_DEVICE auto &result = out[GPU_GRID.x];
    GPU_SHARED B biome[N];
    GPU_SHARED Selection selected;
    for (int i = t; i < N; i += Threads) {
        if (table->plan.radial) {
            // 倾斜轴线按列优先为每格抽一次，包含海格。
            const int x = i % W, y = i / W;
            const int dx = x - (y >> 1) - (W / 2 - (H / 2 >> 1));
            U localState = advance(m.base[2], table->draws[x * H + y]);
            const int d = 180 * abs(distanceHex(dx, y - H / 2) + draw(localState, 3) - 2 - H / 2);
            biome[i] = !result.land[i] ? adjacent(result.land, i, 1)
                       : d >= 65 * H   ? 6
                       : d >= 50 * H   ? 5
                       : d < 9 * H     ? 2
                       : d >= 10 * H && d < 40 * H && m.samples[0][i] >= m.cut[0][0]
                           ? 4
                           : 2 + (m.samples[1][i] >= m.cut[1][0]);
            continue;
        }
        const auto z = table->zones[m.temperature - 1][i / W];
        const int v = m.samples[2][i];
        const bool desert = v < z[3] && v >= z[4] && m.samples[0][i] >= m.cut[0][0];
        const int b = v < z[0]    ? 6
                      : v < z[1]  ? 5
                      : v >= z[2] ? 2
                      : desert    ? 4
                                  : 2 + (m.samples[1][i] >= m.cut[1][0]);
        biome[i] = result.land[i] ? b : adjacent(result.land, i, 1);
    }
    U state = table->plan.radial ? advance(m.base[2], table->draws[N]) : m.base[3];
    U calls = result.calls[3] + (table->plan.radial ? 2 * ClimateDraws + N : 3 * ClimateDraws) +
              !table->plan.temperature;
    if (table->plan.lowerPeaks) {
        barrier();
        for (int i = t; i < N; i += Threads)
            if (result.elevation[i] == 2 && adjacent(biome, i, 1)) result.elevation[i] = 1;
    }
    for (int round = 0; round < 3; ++round) {
        barrier();
        for (int j = t; j < ((N + Threads - 1) / Threads) * Threads; j += Threads) {
            const int i = tile(j);
            selected.record(j, j < N && !biome[i] && adjacent(biome, i, 1));
        }
        selected.scan(t);
        for (int j = t; j < N; j += Threads) {
            const int r = selected.rank(j);
            if (r && ((advance(state, table->draws[r]) >> 16) * table->plan.coastRange >> 16) == 0)
                biome[tile(j)] = 1;
        }
        state = advance(state, table->draws[selected.count]);
        calls += selected.count;
    }
    barrier();
    for (int i = t; i < N; i += Threads) result.biome[i] = biome[i];
    if (!t) {
        result.biome[N] = result.biome[N + 1] = 0;
        result.climateState = state;
        result.calls[4] = calls;
    }
}
