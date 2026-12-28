// 主机在编译时拼入 layout.hpp。每组 256 线程，一个 SIMD 组对应一字位图。
using namespace lakes;
inline void barrier() {
    threadgroup_barrier(mem_flags::mem_threadgroup);
}
inline int int_popcount(U n) {
    return int(popcount(n));
}
inline U ballot(bool flag, int lane) {
    return simd_sum(U(flag) << (lane & 31));
}
inline int firstBit(U bits) {
    return int(ctz(bits));
}
inline void add(threadgroup atomic_int *value, int n) {
    atomic_fetch_add_explicit(value, n, memory_order_relaxed);
}
inline int load(threadgroup atomic_int *value) {
    return atomic_load_explicit(value, memory_order_relaxed);
}
inline void store(threadgroup atomic_int *value, int n) {
    atomic_store_explicit(value, n, memory_order_relaxed);
}
inline void lower(threadgroup atomic_int *value, int n) {
    atomic_fetch_min_explicit(value, n, memory_order_relaxed);
}

inline U advance(U state, Jump step) {
    return step.a * state + step.b;
}
inline int draw(thread U &state, int bound) {
    state = state * 1103515245u + 12345u;
    return ((state >> 16) * bound) >> 16;
}
inline int distanceHex(int x, int y) {
    return max(max(abs(x), abs(y)), abs(x + y));
}

// 仅校验模式调用。保留完整 32 位状态，不能只比较缩放结果或高 16 位。
kernel void probeDraws(device U *states [[buffer(0)]], device const Tables *table [[buffer(1)]],
                       constant U &seed [[buffer(2)]], uint3 group [[threadgroup_position_in_grid]],
                       uint laneId [[thread_index_in_threadgroup]]) {
    const int t = int(laneId);
    const int i = group.x * Threads + t;
    if (i <= Large) states[i] = advance(seed, table->draws[i]);
    if (i < Sites) states[Large + 1 + i] = advance(seed, table->ridge[i]);
}

// 抽中心的次数取决于碰撞，不能假设每个中心只用固定的几个随机数。每张图由一个线程串行抽中心。
kernel void prepare(device Work *work [[buffer(0)]], device const Tables *table [[buffer(1)]],
                    constant U &first [[buffer(2)]], constant int &count [[buffer(3)]],
                    uint3 group [[threadgroup_position_in_grid]],
                    uint laneId [[thread_index_in_threadgroup]]) {
    const int t = int(laneId);
    const int j = group.x * Threads + t;
    if (j >= count) return;
    device auto &m = work[j];
    U state = first + j, calls = Plots + 2 * Large;
    for (int k = 0; k < 5; ++k) {
        m.base[k] = state;
        state = advance(state, table->draws[k ? Large : Small]);
    }
    for (int f = 0; f < 2; ++f) {
        auto centers = m.centers[f];
        for (int i = 0; i < Plates; ++i) {
            int y = draw(state, 64), x = draw(state, 128) - (y >> 1);
            const bool biasRoll = draw(state, 7) >= 3;
            const int bias = biasRoll ? draw(state, 7) - 3 : 0;
            const int dir = draw(state, 6);
            const bool forceRoll = draw(state, 8) >= 4;
            const int force = forceRoll ? draw(state, 8) - 4 : 0;
            calls += 5 + biasRoll + forceRoll;
            for (int k = 0; k < i;) {
                if (distanceHex(centers[k].x - x, centers[k].y - y) < 7) {
                    x = draw(state, 128);
                    y = draw(state, 64);
                    calls += 2;
                    k = 0;
                } else
                    ++k;
            }
            centers[i] = Center{x, y, bias, dir, force};
        }
        m.ridgeStart[f] = state;
        // 8192 个采样点，每点 13 抽。两张场之间还夹着第二组中心的动态抽数。
        for (int i = 0; i < Plates; ++i) state = advance(state, table->draws[Sites]);
        calls += Sites * Plates;
    }
    m.ridgeCalls = calls;
    m.ridgeEnd = state;
}

// 细化时每对列先写偶列的高/2个中点，再写奇列的高+1个样本。序号是原串行流中的位置。
template <int Height, int Initial>
inline void fillField(threadgroup B *z, device B *out, const device Tables *table, U base, int t) {
    constexpr int width = Height * 2, stride = Height + 1;
    for (int i = t; i < (width + 1) * stride; i += Threads) z[i] = 0;
    barrier();
    constexpr int rows = Height / Initial + 1;
    for (int i = t; i < (width / Initial) * rows; i += Threads)
        z[(i / rows * stride + i % rows) * Initial] = advance(base, table->draws[i + 1]) >> 24;
    barrier();
#pragma unroll
    for (int s = Initial / 2, span = 128; s; s >>= 1, span >>= 1) {
        // 最后一轮之后不能再复制：右边界的奇数行仍然为零。
        if (t < stride) z[width * stride + t] = z[t];
        barrier();
        const int mid = Height / (2 * s), perPair = 3 * mid + 1;
        const int prior = width / (2 * s) * (mid + 1);
        for (int i = t; i < width / (2 * s) * perPair; i += Threads) {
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
kernel void fields(device Work *work [[buffer(0)]], device const Tables *table [[buffer(1)]],
                   constant int &climate [[buffer(2)]], uint3 group [[threadgroup_position_in_grid]],
                   uint laneId [[thread_index_in_threadgroup]]) {
    const int t = int(laneId);
    threadgroup B z[129 * 65];
    device auto &m = work[group.y];
    int k = group.x;
    device B *dest = m.noise[k].z;
    const U seed = m.base[k];
    if (climate || k >= 3)
        fillField<64, 8>(z, dest, table, seed, t);
    else if (!k)
        fillField<32, 4>(z, dest, table, seed, t);
    else if (k == 1)
        fillField<64, 4>(z, dest, table, seed, t);
    else
        fillField<64, 2>(z, dest, table, seed, t);
}
kernel void ridges(device Work *work [[buffer(0)]], device const Tables *table [[buffer(1)]],
                   uint3 group [[threadgroup_position_in_grid]],
                   uint laneId [[thread_index_in_threadgroup]]) {
    const int t = int(laneId);
    device auto &m = work[group.y];
    const int f = group.z, i = group.x * Threads + t;
    const int y = i % 64, x = i / 64;
    U state = advance(m.ridgeStart[f], table->ridge[i]);
    int lo = 1000000, hi = 1000000;
    for (int k = 0; k < Plates; ++k) {
        const device auto &s = m.centers[f][k];
        int dx = s.x - (x - (y >> 1)), dy = s.y - y;
        const int dir = int(table->directions[(dx + 160) * 129 + dy + 64]) - 1;
        int adjust = dir == s.dir ? -s.strength : dir == (s.dir + 3) % 6 ? s.strength : 0;
        int d = max(1, distanceHex(dx, dy) + s.bias + draw(state, 3) + adjust);
        hi = min(hi, max(lo, d));
        lo = min(lo, d);
    }
    device B &z = m.noise[3 + f].z[x * 65 + y];
    z = (2 * (255 * lo / hi) + z) / 3;
}

inline int quant(threadgroup atomic_int *hist, int area, int pct) {
    int left = (area * (pct + 1) - 1) / 100;
    for (int i = 0; i < 254; ++i)
        if ((left -= load(hist + i)) < 0) return i;
    return 254;
}
kernel void sampleFields(device Work *work [[buffer(0)]], constant int &climate [[buffer(1)]],
                         constant int &sea [[buffer(2)]], constant int &temp [[buffer(3)]],
                         uint3 group [[threadgroup_position_in_grid]],
                         uint laneId [[thread_index_in_threadgroup]]) {
    const int t = int(laneId);
    device auto &m = work[group.y];
    const int k = group.x;
    const device B *z = m.noise[k].z;
    const int h = (climate || k) ? 64 : 32, s = h + 1, area = 2 * h * h;
    threadgroup atomic_int hist[256];
    store(hist + t, 0);
    barrier();
    // 分位数只计内部采样点；插值却必须读取末行和最右侧的样本。
    for (int i = t; i < area; i += Threads) add(&hist[z[i + i / h]], 1);
    for (int i = t; i < N; i += Threads) {
        int x = (2000 * h / W) * (i % W), y = (1000 * h / H) * (i / W);
        int p = x / 1000 * s + y / 1000, u = x % 1000, v = y % 1000;
        m.samples[k][i] = (((1000 - u) * z[p] + u * z[p + s]) * (1000 - v) +
                           ((1000 - u) * z[p + 1] + u * z[p + 1 + s]) * v) /
                          1000000;
    }
    barrier();
    if (climate) {
        if (!t && k < 2)
            m.cut[k][0] = quant(hist, area,
                                k ? (temp == 2 ? 50 : 44)
                                  : (temp == 1   ? 59
                                     : temp == 3 ? 91
                                                 : 75));
    } else if (k < 3) {
        if (!t) m.cut[k][0] = quant(hist, area, 81 + 7 * k - 4 * (sea - 2));
    } else if (k == 3 && t < 5) {
        const int pct[] = {27, 29, 71, 73, 84};
        m.cut[k][t] = quant(hist, area, pct[t]);
    } else if (k == 4 && t < 2)
        m.cut[k][t] = quant(hist, area, t ? 91 : 84);
}

template <typename T> inline bool adjacent(T v, int i, int target) {
    const int x = i % W, y = i / W;
    const int left = x ? i - 1 : i + W - 1, right = x + 1 < W ? i + 1 : i - W + 1;
    const int slant = (y & 1) ? right : left;
    return v[left] == target || v[right] == target ||
           (y && (v[i - W] == target || v[slant - W] == target)) ||
           (y + 1 < H && (v[i + W] == target || v[slant + W] == target));
}
inline int seamCost(threadgroup atomic_int *values, int x, int length, int radius) {
    int sum = 0;
    for (int k = -radius; k <= radius; ++k) sum += load(values + (x + k + length) % length);
    return sum * 256 + x; // 同分取最小下标
}
// 条件抽数按列优先。每个线程组投票记录 32 格，再对各组的命中数做前缀和。
struct Selection {
    U bits[Threads];
    int offsets[Threads], totals[Threads / 32], count;
    inline void record(int j, bool take) threadgroup {
        const U mask = ballot(take, j);
        if (!(j & 31)) bits[j >> 5] = mask;
    }
    // 每线程可有多个命中。仅在调用方完成上一次读取后复用 totals。
    inline int inclusive(int n, int t) threadgroup {
        const int lane = t & 31, warp = t >> 5;
        int sum = simd_prefix_inclusive_sum(n);
        if (lane == 31) totals[warp] = sum;
        barrier();
        for (int k = 0; k < warp; ++k) sum += totals[k];
        return sum;
    }
    inline void scan(int t) threadgroup {
        barrier();

        const int n = t < (N + 31) / 32 ? int_popcount(bits[t]) : 0;
        const int sum = inclusive(n, t);
        offsets[t] = sum - n;
        if (t == Threads - 1) count = sum;
        barrier();
    }
    inline int rank(int j) const threadgroup {
        const U mask = bits[j >> 5], flag = 1u << (j & 31);
        return mask & flag ? offsets[j >> 5] + int_popcount(mask & (flag - 1)) + 1 : 0;
    }
};
static_assert(N <= Threads * 32 && W + H <= Threads);
inline int tile(int j) {
    return j % H * W + j / H;
}

kernel void terrain(device Work *work [[buffer(0)]], device const Tables *table [[buffer(1)]],
                    device Snapshot *out [[buffer(2)]], uint3 group [[threadgroup_position_in_grid]],
                    uint laneId [[thread_index_in_threadgroup]]) {
    const int t = int(laneId);
    device auto &m = work[group.x];
    device auto &result = out[group.x];
    threadgroup B bank[2][N + 2];
    threadgroup atomic_int cols[W], rows[H], bestX, bestY;
    threadgroup Selection selected;
    threadgroup B *land = bank[0];
    if (!t) {
        land[0] = 2;
        result.elevation[0] = result.elevation[N + 1] = result.land[N + 1] = 0;
    }
    for (int i = t; i < N; i += Threads) land[i + 1] = m.samples[0][i] < m.cut[0][0];
    barrier();
    for (int layer = 1; layer < 3; ++layer) {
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
        threadgroup B *next = bank[layer & 1];
        // 判定看平移前的零基格。平移从零基读，叠层在一基写；无平移时不覆盖末格。
        for (int j = t; j <= N; j += Threads) {
            const int i = j - 1;
            const bool add =
                j && m.samples[layer][i] < m.cut[layer][0] && land[i] != 1 && !adjacent(land, i, 1);
            const int source = sx || sy ? ((j / W + sy) % H) * W + (j + sx) % W : j;
            next[j] = add ? 1 : land[source];
        }
        barrier();
        land = next;
    }
    for (int i = t; i <= N; i += Threads) {
        if (i < N && land[i] == 2) land[i] = 1;
        result.land[i] = land[i];
    }
    barrier();
    const device int *c = m.cut[3];
    for (int j = t; j < ((N + Threads - 1) / Threads) * Threads; j += Threads) {
        bool coast = false;
        if (j < N) {
            const int i = tile(j), u = m.samples[3][i], v = m.samples[4][i];
            int e = 0;
            if (land[i + 1]) {
                if (v >= m.cut[4][1] && u < c[4]) {
                    e = 2;
                    coast = adjacent(land, i, 0);
                } else if (v >= m.cut[4][0] || (u >= c[0] && u <= c[1]) || (u >= c[2] && u <= c[3]))
                    e = 1;
            }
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
        result.calls[0] = Plots;
        result.calls[1] = m.ridgeCalls;
        result.calls[2] = m.ridgeCalls + selected.count;
        result.coastState = advance(m.ridgeEnd, table->draws[selected.count]);
    }
}

// 从非空位图中取第 k 个 1，k 从零开始。每次二分只保留包含目标位的半区。
inline int selectBit(U bits, int k) {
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

// 按列收集非山陆格。抽取一个候选只删除对应位，不挪动其他候选，也不交换末项。
kernel void lonely(device Work *work [[buffer(0)]], device const Tables *table [[buffer(1)]],
                   device Snapshot *out [[buffer(2)]], uint3 group [[threadgroup_position_in_grid]],
                   uint laneId [[thread_index_in_threadgroup]]) {
    const int t = int(laneId);
    device auto &result = out[group.x];
    threadgroup Selection pool;
    threadgroup B open[N];
    threadgroup atomic_int land;
    if (!t) store(&land, 0);
    barrier();
    int n = 0;
    for (int i = t; i < N; i += Threads) {
        n += result.land[i];
        open[i] = result.land[i] && result.elevation[i] != 2;
    }
    add(&land, n);
    barrier();
    for (int j = t; j < ((N + Threads - 1) / Threads) * Threads; j += Threads)
        pool.record(j, j < N && open[tile(j)]);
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
    int need = max(0, load(&land) / 11 - (load(&land) - pool.count)) + 1;
    for (int remaining = pool.count; remaining && need; --remaining) {
        const int k = draw(state, remaining);
        const int bucket = firstBit(ballot(groupEnd > k, t));
        const int before = simd_shuffle(groupEnd, max(0, bucket - 1));
        groupEnd -= t >= bucket;
        const int relative = k - (bucket ? before : 0);
        const int wordEnd = pool.offsets[bucket * 32 + t];
        const int word = firstBit(ballot(wordEnd > relative, t));
        const int previous = simd_shuffle(wordEnd, max(0, word - 1));
        pool.offsets[bucket * 32 + t] = wordEnd - (t >= word);
        simdgroup_barrier(mem_flags::mem_threadgroup);
        // 只有落点判定有依赖。由同一线程读写位图和邻山状态，其他线程负责按秩定位。
        if (!t) {
            const int j = bucket * 32 + word;
            const int bit = selectBit(pool.bits[j], relative - (word ? previous : 0));
            pool.bits[j] &= ~(1u << bit);
            const int i = tile(j * 32 + bit);
            if (i >= W && i < N - W && !adjacent(open, i, 0)) {
                open[i] = 0;
                result.elevation[i] = 2;
                --need;
            }
        }
        need = simd_shuffle(need, 0);
    }
    if (!t) {
        // 达标提前退出后仍须支付剩余抽数。整池的总跨度已知，直接从起点跳到终点。
        device auto &m = work[group.x];
        result.calls[3] = result.calls[2] + pool.count;
        result.lonelyState = advance(result.coastState, table->draws[pool.count]);
        m.base[0] = result.lonelyState;
        for (int k = 1; k <= 3; ++k) m.base[k] = advance(m.base[k - 1], table->draws[Large]);
    }
}

kernel void climate(device Work *work [[buffer(0)]], device const Tables *table [[buffer(1)]],
                    device Snapshot *out [[buffer(2)]], uint3 group [[threadgroup_position_in_grid]],
                    uint laneId [[thread_index_in_threadgroup]]) {
    const int t = int(laneId);
    device auto &m = work[group.x];
    device auto &result = out[group.x];
    threadgroup B biome[N];
    threadgroup Selection selected;
    for (int i = t; i < N; i += Threads) {
        const auto z = table->zones[i / W];
        const int v = m.samples[2][i];
        const bool desert = v < z[3] && v >= z[4] && m.samples[0][i] >= m.cut[0][0];
        const int b = v < z[0]    ? 6
                      : v < z[1]  ? 5
                      : v >= z[2] ? 2
                      : desert    ? 4
                                  : 2 + (m.samples[1][i] >= m.cut[1][0]);
        biome[i] = result.land[i] ? b : adjacent(result.land, i, 1);
    }
    U state = m.base[3], calls = result.calls[3] + 3 * Large;
    for (int round = 0; round < 3; ++round) {
        barrier();
        for (int j = t; j < ((N + Threads - 1) / Threads) * Threads; j += Threads) {
            const int i = tile(j);
            selected.record(j, j < N && !biome[i] && adjacent(biome, i, 1));
        }
        selected.scan(t);
        for (int j = t; j < N; j += Threads) {
            const int r = selected.rank(j);
            if (r && (advance(state, table->draws[r]) >> 30) == 0) biome[tile(j)] = 1;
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
