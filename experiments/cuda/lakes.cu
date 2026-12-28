// 由 kernel.hpp.in 在前面拼入共用的 layout.hpp。不依赖 CUDA Toolkit 的设备端头文件。
using namespace lakes;
__device__ U advance(U state, Jump step) {
    return step.a * state + step.b;
}
__device__ int draw(U &state, int bound) {
    state = state * 1103515245u + 12345u;
    return ((state >> 16) * bound) >> 16;
}
__device__ int distanceHex(int x, int y) {
    return max(max(abs(x), abs(y)), abs(x + y));
}

// 仅校验模式调用。保留完整 32 位状态，不能只比较缩放结果或高 16 位。
extern "C" __global__ void probeDraws(U *states, const Tables *table, U seed) {
    const int i = blockIdx.x * Threads + threadIdx.x;
    if (i <= Large) states[i] = advance(seed, table->draws[i]);
    if (i < Sites) states[Large + 1 + i] = advance(seed, table->ridge[i]);
}

// 抽中心的次数取决于碰撞，不能假设每个中心只用固定的几个随机数。每张图由一个线程串行抽中心。
extern "C" __global__ void prepare(Work *work, const Tables *table, U first, int count) {
    const int j = blockIdx.x * blockDim.x + threadIdx.x;
    if (j >= count) return;
    auto &m = work[j];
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
            centers[i] = {x, y, bias, dir, force};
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
template <int Height, int Initial> __device__ void fillField(B *z, B *out, const Tables *table, U base) {
    constexpr int width = Height * 2, stride = Height + 1;
    const int t = threadIdx.x;
    for (int i = t; i < (width + 1) * stride; i += Threads) z[i] = 0;
    __syncthreads();
    constexpr int rows = Height / Initial + 1;
    for (int i = t; i < (width / Initial) * rows; i += Threads)
        z[(i / rows * stride + i % rows) * Initial] = advance(base, table->draws[i + 1]) >> 24;
    __syncthreads();
#pragma unroll
    for (int s = Initial / 2, span = 128; s; s >>= 1, span >>= 1) {
        // 最后一轮之后不能再复制：右边界的奇数行仍然为零。
        if (t < stride) z[width * stride + t] = z[t];
        __syncthreads();
        const int half = Height / (2 * s), perPair = 3 * half + 1;
        const int prior = width / (2 * s) * (half + 1);
        for (int i = t; i < width / (2 * s) * perPair; i += Threads) {
            const int r = i % perPair;
            const int x = (2 * (i / perPair) + (r >= half)) * s;
            const int y = (r < half ? 2 * r + 1 : r - half) * s;
            const int p = x * stride + y, dx = (x & s) * stride, dy = y & s;
            const int mean = (z[p - dx - dy] + z[p - dx + dy] + z[p + dx - dy] + z[p + dx + dy]) >> 2;
            const U noise = advance(base, table->draws[prior + i + 1]) >> 16;
            const int value = mean + int((noise * span) >> 16) - span / 2;
            z[p] = min(255, max(0, value));
        }
        __syncthreads();
    }
    for (int i = t; i < (width + 1) * stride; i += Threads) out[i] = z[i];
}
extern "C" __global__ void fields(Work *work, const Tables *table, int climate) {
    __shared__ B z[129 * 65];
    auto &m = work[blockIdx.y];
    int k = blockIdx.x;
    B *dest = m.noise[k].z;
    const U seed = m.base[k];
    if (climate || k >= 3)
        fillField<64, 8>(z, dest, table, seed);
    else if (!k)
        fillField<32, 4>(z, dest, table, seed);
    else if (k == 1)
        fillField<64, 4>(z, dest, table, seed);
    else
        fillField<64, 2>(z, dest, table, seed);
}
extern "C" __global__ void ridges(Work *work, const Tables *table) {
    auto &m = work[blockIdx.y];
    const int f = blockIdx.z, i = blockIdx.x * Threads + threadIdx.x;
    const int y = i % 64, x = i / 64;
    U state = advance(m.ridgeStart[f], table->ridge[i]);
    int lo = 1000000, hi = 1000000;
    for (int k = 0; k < Plates; ++k) {
        const auto &s = m.centers[f][k];
        int dx = s.x - (x - (y >> 1)), dy = s.y - y;
        const int dir = int(table->directions[(dx + 160) * 129 + dy + 64]) - 1;
        int adjust = dir == s.dir ? -s.strength : dir == (s.dir + 3) % 6 ? s.strength : 0;
        int d = max(1, distanceHex(dx, dy) + s.bias + draw(state, 3) + adjust);
        hi = min(hi, max(lo, d));
        lo = min(lo, d);
    }
    B &z = m.noise[3 + f].z[x * 65 + y];
    z = (2 * (255 * lo / hi) + z) / 3;
}

__device__ int quant(const int *hist, int area, int pct) {
    int left = (area * (pct + 1) - 1) / 100;
    for (int i = 0; i < 254; ++i)
        if ((left -= hist[i]) < 0) return i;
    return 254;
}
extern "C" __global__ void sampleFields(Work *work, int climate, int sea, int temp) {
    auto &m = work[blockIdx.y];
    const int k = blockIdx.x, t = threadIdx.x;
    const B *z = m.noise[k].z;
    const int h = (climate || k) ? 64 : 32, s = h + 1, area = 2 * h * h;
    __shared__ int hist[256];
    hist[t] = 0;
    __syncthreads();
    // 分位数只计内部采样点；插值却必须读取末行和最右侧的样本。
    for (int i = t; i < area; i += Threads) atomicAdd(&hist[z[i + i / h]], 1);
    for (int i = t; i < N; i += Threads) {
        int x = (2000 * h / W) * (i % W), y = (1000 * h / H) * (i / W);
        int p = x / 1000 * s + y / 1000, u = x % 1000, v = y % 1000;
        m.samples[k][i] = (((1000 - u) * z[p] + u * z[p + s]) * (1000 - v) +
                           ((1000 - u) * z[p + 1] + u * z[p + 1 + s]) * v) /
                          1000000;
    }
    __syncthreads();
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

__device__ bool adjacent(const B *v, int i, int target) {
    const int x = i % W, y = i / W;
    const int left = x ? i - 1 : i + W - 1, right = x + 1 < W ? i + 1 : i - W + 1;
    const int slant = (y & 1) ? right : left;
    return v[left] == target || v[right] == target ||
           (y && (v[i - W] == target || v[slant - W] == target)) ||
           (y + 1 < H && (v[i + W] == target || v[slant + W] == target));
}
__device__ int seamCost(const int *values, int x, int length, int radius) {
    int sum = 0;
    for (int k = -radius; k <= radius; ++k) sum += values[(x + k + length) % length];
    return sum * 256 + x; // 同分取最小下标
}
// 条件抽数按列优先。每个线程组投票记录 32 格，再对各组的命中数做前缀和。
struct Selection {
    U bits[Threads];
    int offsets[Threads], totals[Threads / 32], count;
    __device__ void record(int j, bool take) {
        const U mask = __ballot_sync(0xffffffffu, take);
        if (!(j & 31)) bits[j >> 5] = mask;
    }
    // 每线程可有多个命中。仅在调用方完成上一次读取后复用 totals。
    __device__ int inclusive(int n) {
        const int t = threadIdx.x, lane = t & 31, warp = t >> 5;
        int sum = n;
        for (int delta = 1; delta < 32; delta *= 2) {
            const int prev = __shfl_up_sync(0xffffffffu, sum, delta);
            if (lane >= delta) sum += prev;
        }
        if (lane == 31) totals[warp] = sum;
        __syncthreads();
        for (int k = 0; k < warp; ++k) sum += totals[k];
        return sum;
    }
    __device__ void scan() {
        __syncthreads();
        const int t = threadIdx.x;
        const int n = t < (N + 31) / 32 ? __popc(bits[t]) : 0;
        const int sum = inclusive(n);
        offsets[t] = sum - n;
        if (t == Threads - 1) count = sum;
        __syncthreads();
    }
    __device__ int rank(int j) const {
        const U mask = bits[j >> 5], flag = 1u << (j & 31);
        return mask & flag ? offsets[j >> 5] + __popc(mask & (flag - 1)) + 1 : 0;
    }
};
static_assert(N <= Threads * 32 && W + H <= Threads);
__device__ int tile(int j) {
    return j % H * W + j / H;
}

extern "C" __global__ void terrain(Work *work, const Tables *table, Snapshot *out) {
    const int t = threadIdx.x;
    auto &m = work[blockIdx.x];
    auto &result = out[blockIdx.x];
    __shared__ B bank[2][N + 2];
    __shared__ int cols[W], rows[H], bestX, bestY;
    __shared__ Selection selected;
    B *land = bank[0];
    if (!t) {
        land[0] = 2;
        result.elevation[0] = result.elevation[N + 1] = result.land[N + 1] = 0;
    }
    for (int i = t; i < N; i += Threads) land[i + 1] = m.samples[0][i] < m.cut[0][0];
    __syncthreads();
    for (int layer = 1; layer < 3; ++layer) {
        if (t < W) cols[t] = 0;
        if (t < H) rows[t] = 0;
        if (!t) bestX = bestY = 0x7fffffff;
        __syncthreads();
        for (int i = t; i < N; i += Threads)
            if (land[i + 1]) {
                atomicAdd(&cols[i % W], 1);
                atomicAdd(&rows[i / W], 1);
            }
        __syncthreads();
        if (t < W) atomicMin(&bestX, seamCost(cols, t, W, W / 10));
        if (t < H) atomicMin(&bestY, seamCost(rows, t, H, H / 15));
        __syncthreads();
        const int sx = bestX & 255, sy = bestY & 255;
        B *next = bank[layer & 1];
        // 判定看平移前的零基格。平移从零基读，叠层在一基写；无平移时不覆盖末格。
        for (int j = t; j <= N; j += Threads) {
            const int i = j - 1;
            const bool add =
                j && m.samples[layer][i] < m.cut[layer][0] && land[i] != 1 && !adjacent(land, i, 1);
            const int source = sx || sy ? ((j / W + sy) % H) * W + (j + sx) % W : j;
            next[j] = add ? 1 : land[source];
        }
        __syncthreads();
        land = next;
    }
    for (int i = t; i <= N; i += Threads) {
        if (i < N && land[i] == 2) land[i] = 1;
        result.land[i] = land[i];
    }
    __syncthreads();
    const int *c = m.cut[3];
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
    selected.scan();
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
__device__ int selectBit(U bits, int k) {
    int pos = 0;
#pragma unroll
    for (int step = 16; step; step >>= 1) {
        int n = __popc(bits & ((1u << step) - 1));
        if (k >= n) {
            k -= n;
            pos += step;
            bits >>= step;
        }
    }
    return pos;
}

// 按列收集非山陆格。抽取一个候选只删除对应位，不挪动其他候选，也不交换末项。
extern "C" __global__ void lonely(Work *work, const Tables *table, Snapshot *out) {
    const int t = threadIdx.x;
    auto &result = out[blockIdx.x];
    __shared__ Selection pool;
    __shared__ B open[N];
    __shared__ int land;
    if (!t) land = 0;
    __syncthreads();
    int n = 0;
    for (int i = t; i < N; i += Threads) {
        n += result.land[i];
        open[i] = result.land[i] && result.elevation[i] != 2;
    }
    atomicAdd(&land, n);
    __syncthreads();
    for (int j = t; j < ((N + Threads - 1) / Threads) * Threads; j += Threads)
        pool.record(j, j < N && open[tile(j)]);
    pool.scan();
    // 先按 1024 格分组，组内再按 32 格分字。维护两级右端点，删除只更新两个后缀。
    const int groupBase = pool.offsets[t & ~31];
    const int end = (t + 1 < Threads ? pool.offsets[t + 1] : pool.count) - groupBase;
    int groupEnd = t < Threads / 32 - 1 ? pool.offsets[(t + 1) * 32] : pool.count;
    __syncthreads();
    pool.offsets[t] = end;
    __syncthreads();
    if (t >= 32) return;
    U state = result.coastState;
    int need = max(0, land / 11 - (land - pool.count)) + 1;
    for (int remaining = pool.count; remaining && need; --remaining) {
        const int k = draw(state, remaining);
        const int group = __ffs(__ballot_sync(0xffffffffu, groupEnd > k)) - 1;
        const int before = __shfl_sync(0xffffffffu, groupEnd, max(0, group - 1));
        groupEnd -= t >= group;
        const int local = k - (group ? before : 0);
        const int wordEnd = pool.offsets[group * 32 + t];
        const int word = __ffs(__ballot_sync(0xffffffffu, wordEnd > local)) - 1;
        const int previous = __shfl_sync(0xffffffffu, wordEnd, max(0, word - 1));
        pool.offsets[group * 32 + t] = wordEnd - (t >= word);
        // 只有落点判定有依赖。由同一线程读写位图和邻山状态，其他线程负责按秩定位。
        if (!t) {
            const int j = group * 32 + word;
            const int bit = selectBit(pool.bits[j], local - (word ? previous : 0));
            pool.bits[j] &= ~(1u << bit);
            const int i = tile(j * 32 + bit);
            if (i >= W && i < N - W && !adjacent(open, i, 0)) {
                open[i] = 0;
                result.elevation[i] = 2;
                --need;
            }
        }
        need = __shfl_sync(0xffffffffu, need, 0);
    }
    if (!t) {
        // 达标提前退出后仍须支付剩余抽数。整池的总跨度已知，直接从起点跳到终点。
        auto &m = work[blockIdx.x];
        result.calls[3] = result.calls[2] + pool.count;
        result.lonelyState = advance(result.coastState, table->draws[pool.count]);
        m.base[0] = result.lonelyState;
        for (int k = 1; k <= 3; ++k) m.base[k] = advance(m.base[k - 1], table->draws[Large]);
    }
}

extern "C" __global__ void climate(Work *work, const Tables *table, Snapshot *out) {
    auto &m = work[blockIdx.x];
    auto &result = out[blockIdx.x];
    __shared__ B biome[N];
    __shared__ Selection selected;
    const int t = threadIdx.x;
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
        __syncthreads();
        for (int j = t; j < ((N + Threads - 1) / Threads) * Threads; j += Threads) {
            const int i = tile(j);
            selected.record(j, j < N && !biome[i] && adjacent(biome, i, 1));
        }
        selected.scan();
        for (int j = t; j < N; j += Threads) {
            const int r = selected.rank(j);
            if (r && (advance(state, table->draws[r]) >> 30) == 0) biome[tile(j)] = 1;
        }
        state = advance(state, table->draws[selected.count]);
        calls += selected.count;
    }
    __syncthreads();
    for (int i = t; i < N; i += Threads) result.biome[i] = biome[i];
    if (!t) {
        result.biome[N] = result.biome[N + 1] = 0;
        result.climateState = state;
        result.calls[4] = calls;
    }
}
