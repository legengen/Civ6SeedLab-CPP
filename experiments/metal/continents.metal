// 接在 lakes.metal 后编译。每图一个线程块，格号 N 表示不存在的极区邻居。
inline void syncAll() {
    threadgroup_barrier(mem_flags::mem_device | mem_flags::mem_threadgroup);
}
namespace {
constant constexpr int Side = 6;
struct Neighbors {
    int v[Side];
    explicit Neighbors(int i) thread {
        const int x = i % W, y = i / W;
        const int west = x ? i - 1 : i + W - 1, east = x + 1 < W ? i + 1 : i - W + 1;
        const int lo = y & 1 ? i : west, hi = y & 1 ? east : i;
        // CPU 大陆扩张的原始方向优先级 5、3、1、2、0、4。
        v[0] = y + 1 < H ? hi + W : N;
        v[1] = west;
        v[2] = y ? hi - W : N;
        v[3] = y ? lo - W : N;
        v[4] = east;
        v[5] = y + 1 < H ? lo + W : N;
    }
};

// 指针只往更小的格号移动。若原父节点不是自身，还要把原来的两棵树连起来。
inline void merge(threadgroup atomic_int *parent, int x, int y) {
    while (x != y) {
        int high = max(x, y), low = min(x, y);
        int old = atomic_fetch_min_explicit(parent + high, low, memory_order_relaxed);
        if (old == high) break;
        x = low;
        y = old;
    }
}
constant constexpr int Stride = ActionStep;
static_assert(N < Stride && N * 3 < 32768);
// 先按面积降序、同面积按最小格号升序选前六，再按 CPU 的严格门槛和同分让位规则分名额。
inline void divide(device Areas &a, threadgroup atomic_int *top, int total) {
    const int largest = load(top) / Stride;
    int minimum = total / Continents / 3;
    if (largest && largest < minimum) {
        if (!load(top + Continents - 1)) {
            a.groups = -1;
            return;
        }
        minimum = load(top + Continents - 1) / Stride;
    }
    int count = 0;
    while (count < Continents && load(top + count) / Stride > minimum) ++count;
    const int groups = count ? count : int(largest > 0);
    a.groups = groups;
    if (!groups) return;
    int size[Continents], div[Continents], anchor[Continents];
    for (int i = 0; i < groups; ++i) {
        size[i] = load(top + i) / Stride;
        anchor[i] = N - load(top + i) % Stride;
        div[i] = 1;
    }
    for (int k = count; k < Continents; ++k) {
        ++div[0];
        for (int i = 1; i < groups && size[i - 1] * div[i] <= size[i] * div[i - 1]; ++i) {
            const int s = size[i - 1], d = div[i - 1], id = anchor[i - 1];
            size[i - 1] = size[i];
            div[i - 1] = div[i];
            anchor[i - 1] = anchor[i];
            size[i] = s;
            div[i] = d;
            anchor[i] = id;
        }
    }
    for (int i = 0; i < groups; ++i) {
        a.anchor[i] = anchor[i];
        a.divisions[i] = div[i];
    }
}
} // 匿名命名空间

kernel void labelAreas(device Areas *areas [[buffer(0)]], device const Snapshot *input [[buffer(1)]],
                       device Geography *output [[buffer(2)]], uint group [[threadgroup_position_in_grid]],
                       uint tid [[thread_index_in_threadgroup]]) {
    const int t = int(tid);
    device auto &a = areas[group];
    device auto &g = output[group];
    const device auto &s = input[group];
    threadgroup atomic_int parent[N], total, top[Continents];
    // 连接分量的暂存标签复用 size；父指针独占约 28 KiB 线程组内存。
    device short *code = a.size;
    if (!t) store(&total, 0);
    if (t < Continents) store(top + t, 0);
    int n = 0;
    for (int i = t; i < N; i += Threads) {
        n += s.land[i];
        code[i] = !s.land[i] ? 0 : s.elevation[i] == 2 ? 2 : 1;
    }
    syncAll();
    add(&total, n);
    // 先为同类格任选一条严格递减的边，归并为短链。后面只需连接不同链的根。
    for (int i = t; i < N; i += Threads) {
        const Neighbors near(i);
        int p = i;
#pragma unroll
        for (int d = 1; d <= 3; ++d) {
            const int j = near.v[d];
            if (j < p && code[i] == code[j]) p = j;
        }
        store(parent + i, p);
    }
    syncAll();
    for (int i = t; i < N; i += Threads) {
        int r = i;
        while (load(parent + r) != r) r = load(parent + r);
        code[i] = short(code[i] * N + r);
    }
    syncAll();
    for (int i = t; i < N; i += Threads) {
        const Neighbors near(i);
        // 西边含跨缝边，另两边取上一行。山脉本身不参与陆块或湖泊计数。
        if (code[i] >= 2 * N) continue;
#pragma unroll
        for (int d = 1; d <= 3; ++d) {
            const int j = near.v[d];
            if (j < N && code[i] != code[j] && code[i] / N == code[j] / N)
                merge(parent, code[i] % N, code[j] % N);
        }
    }
    syncAll();
    for (int i = t; i < N; i += Threads) {
        int r = code[i] % N;
        while (load(parent + r) != r) r = load(parent + r);
        code[i] = short(r);
        a.root[i] = s.land[i] && s.elevation[i] != 2 ? short(r) : -1;
    }
    syncAll();
    for (int i = t; i < N; i += Threads) store(parent + i, 0);
    syncAll();
    for (int i = t; i < N; i += Threads) add(parent + code[i], 1);
    syncAll();
    for (int i = t; i < N; i += Threads) {
        g.lake[i] = !s.land[i] && load(parent + code[i]) <= 9;
        a.size[i] = short(load(parent + i));
        if (a.root[i] != i) continue;
        int key = load(parent + i) * Stride + N - i;
        for (int k = 0; k < Continents && key; ++k) {
            int old = atomic_fetch_max_explicit(top + k, key, memory_order_relaxed);
            key = min(key, old);
        }
    }
    syncAll();
    if (!t) {
        g.land = load(&total);
        divide(a, top, load(&total));
    }
}

namespace {
constant constexpr int Unclaimed = 0x7fffffff;
// 每次取队头至多 256 个父格。各子格竞争的键是「父格队列序号、方向优先级、洲号」。
// 再按父格和方向顺序压紧胜者，绝不能按 atomic 操作的完成次序入队。
struct Wave {
    atomic_int tag[N + 1];
    Selection boundary;
    int centers[Continents + 1];

    inline int expand(int end, device int *queue, int t) threadgroup {

        for (int head = 0; head < end;) {
            const int p = head + t, next = min(head + Threads, end);
            const bool active = p < end;
            const int i = active ? queue[p] : 0;
            const Neighbors near(i);
            const int key = ((p * Side + 1) << 3) | (active ? load(tag + i) & 7 : 0);
            syncAll();
            if (active) {
#pragma unroll
                for (int d = 0; d < Side; ++d) lower(tag + near.v[d], key + d * 8);
            }
            syncAll();
            U wins = 0;
            if (active) {
#pragma unroll
                for (int d = 0; d < Side; ++d)
                    if (load(tag + near.v[d]) == key + d * 8) wins |= 1u << d;
            }
            int count = int_popcount(wins);
            int sum = boundary.inclusive(count, t);
            if (t == Threads - 1) boundary.count = end + sum;
            int pos = end + sum - count;
            while (wins) {
                queue[pos++] = short(near.v[firstBit(wins)]);
                wins &= wins - 1;
            }
            syncAll();
            head = next;
            end = boundary.count;
        }
        return queue[end - 1];
    }

    inline int split(device Areas &a, const device Snapshot &s, device Geography &g, int anchor, int div,
                     int offset, int t) threadgroup {
        device int *queue = a.x;

        if (div == 1) {
            for (int i = t; i < N; i += Threads)
                if (a.root[i] == anchor) g.continent[i] = offset;
            return 1;
        }
        if (!t) store(tag + N, -1);
        for (int i = t; i < N; i += Threads) {
            bool inside = a.root[i] == anchor;
            if (!inside && s.land[i]) {
                const Neighbors near(i);
                int count = 0;
#pragma unroll
                for (int d = 0; d < Side; ++d) {
                    const int j = near.v[d];
                    count += j < N && a.root[j] == anchor;
                }
                inside = count >= 5;
            }
            store(tag + i, inside ? Unclaimed : -1);
        }
        syncAll();
        for (int i = t; i < ((N + Threads - 1) / Threads) * Threads; i += Threads) {
            bool source = false;
            if (i < N && load(tag + i) >= 0) {
                const Neighbors near(i);
#pragma unroll
                for (int d = 0; d < Side; ++d) {
                    const int j = near.v[d];
                    source |= j < N && load(tag + j) < 0;
                }
            }
            boundary.record(i, source);
        }
        boundary.scan(t);
        const int border = max(1, boundary.count);
        for (int i = t; i < N; i += Threads) {
            const int r = boundary.rank(i);
            if (r) queue[r - 1] = short(i);
        }
        if (!boundary.count && !t) queue[0] = short(anchor);
        syncAll();
        // 与增量 CPU 算法独立：每次从有序边界和已选中心重放完整的多源广搜。
        int used = 0;
        while (used < div) {
            for (int i = t; i < N; i += Threads)
                if (load(tag + i) >= 0) store(tag + i, Unclaimed);
            syncAll();
            for (int k = t; k < border; k += Threads) store(tag + queue[k], 0);
            if (t < used) {
                queue[border + t] = short(centers[t]);
                store(tag + centers[t], 0);
            }
            syncAll();
            const int last = expand(border + used, queue, t);
            // 全部格都是来源时，第一轮保留队尾，此后不可重复加入中心。
            const bool exhausted = !load(tag + last);
            if (used && exhausted) break;
            if (!t) centers[used] = last;
            ++used;
            syncAll();
            if (exhausted) break;
        }
        syncAll();
        for (int i = t; i < N; i += Threads)
            if (load(tag + i) >= 0) store(tag + i, Unclaimed);
        syncAll();
        if (t < used) {
            queue[t] = short(centers[t]);
            store(tag + centers[t], t);
        }
        syncAll();
        expand(used, queue, t);
        for (int i = t; i < N; i += Threads)
            if (load(tag + i) >= 0 && load(tag + i) != Unclaimed)
                g.continent[i] = offset + (load(tag + i) & 7);
        return used;
    }
};
static_assert(sizeof(Wave) < 32 * 1024);
} // 匿名命名空间

kernel void splitContinents(device Areas *areas [[buffer(0)]], device const Snapshot *input [[buffer(1)]],
                            device Geography *output [[buffer(2)]],
                            uint group [[threadgroup_position_in_grid]],
                            uint tid [[thread_index_in_threadgroup]]) {
    const int t = int(tid);
    device auto &a = areas[group];
    device auto &g = output[group];
    threadgroup Wave wave;
    for (int i = t; i < N + 2; i += Threads) g.continent[i] = a.groups < 0 ? -1 : i == N + 1 ? -3 : -2;
    int offset = 0;
    for (int k = 0; k < a.groups; ++k) {
        syncAll();
        offset += wave.split(a, input[group], g, a.anchor[k], a.divisions[k], offset, t);
    }
    if (!t) g.count = offset;
}

namespace {
// 只对小岛中心、山地和小水域找最近源。先找第一个非空六角环，再在整环中决胜。
// 粗分时优先洲号小者，补空时优先格号小者。两次都只能读本轮开始时的来源。
template <bool coarse>
inline int nearest(int i, const threadgroup char *labels, const device B *elevation) {
    const int x = i % W, y = i / W;
    for (int d = 0; d <= W + H; ++d) {
        int best = N;
        for (int v = max(-y, -d); v <= min(H - 1 - y, d); ++v) {
            int row = y + v;
            const int left = max(-d, -d - v), right = min(d, d - v);
            const int step = abs(v) == d ? 1 : right - left;
            for (int u = left; u <= right; u += step) {
                const int col = (x + u + (row >> 1) - (y >> 1) + 2 * W) % W;
                const int j = row * W + col;
                if (labels[j] >= 0 && (!coarse || elevation[j] != 2))
                    best = min(best, coarse ? int(labels[j]) : j);
            }
        }
        if (best != N) return coarse ? best : labels[best];
    }
    return -1;
}
} // 匿名命名空间

kernel void finishContinents(device Areas *areas [[buffer(0)]], device const Snapshot *input [[buffer(1)]],
                             device Geography *output [[buffer(2)]],
                             uint group [[threadgroup_position_in_grid]],
                             uint tid [[thread_index_in_threadgroup]]) {
    const int t = int(tid);
    device auto &a = areas[group];
    device auto &g = output[group];
    const device auto &s = input[group];
    threadgroup char labels[N], island[N];
    threadgroup B masks[2][N + 1];
    threadgroup atomic_int edge, invalid;
    if (!t) {
        masks[0][N] = masks[1][N] = 0;
        store(&edge, 0);
        store(&invalid, 0);
    }
    // 分洲广搜队列已失效，复用为岛屿中心的坐标和。
    for (int i = t; i < N; i += Threads) a.x[i] = a.y[i] = 0;
    syncAll();
    for (int i = t; i < N; i += Threads) {
        labels[i] = g.continent[i];
        const int r = a.root[i];
        if (r >= 0 && g.continent[r] < 0) {
            atomic_fetch_add_explicit((device atomic_int *)a.x + r, i % W - ((i / W) >> 1),
                                      memory_order_relaxed);
            atomic_fetch_add_explicit((device atomic_int *)a.y + r, i / W, memory_order_relaxed);
        }
    }
    syncAll();
    if (g.count) {
        for (int i = t; i < N; i += Threads)
            if (a.root[i] == i && labels[i] < 0) {
                const int row = a.y[i] / a.size[i], col = a.x[i] / a.size[i] + (row >> 1);
                island[i] = nearest<true>(row * W + (col + W) % W, labels, s.elevation);
            }
        syncAll();
        for (int i = t; i < N; i += Threads) {
            const int r = a.root[i];
            if (r >= 0 && g.continent[r] < 0) labels[i] = island[r];
        }
        syncAll();
        for (int i = t; i < N; i += Threads) {
            int z = labels[i];
            if (!s.land[i] && !g.lake[i])
                z = -1;
            else if (z < 0) {
                z = nearest<false>(i, labels, s.elevation);
                if (z < 0) store(&invalid, 1);
            }
            g.continent[i] = z;
        }
    }
    // 只传递陆格起源的位。允许通过水格，水格自己不计边界；取第一次发现异洲的环数。
    for (int i = t; i < N; i += Threads) {
        g.boundary[i] = 0;
        masks[0][i] = s.land[i] && g.continent[i] >= 0 ? 1u << g.continent[i] : 0;
    }
    for (int d = 1; d <= 3; ++d) {
        syncAll();
        const threadgroup B *prev = masks[(d - 1) & 1];
        for (int i = t; i < N; i += Threads) {
            const Neighbors near(i);
            int bits = prev[i];
#pragma unroll
            for (int k = 0; k < Side; ++k) bits |= prev[near.v[k]];
            masks[d & 1][i] = B(bits);
            if (s.land[i] && !g.boundary[i] && (bits & (bits - 1))) g.boundary[i] = d;
        }
    }
    int n = 0;
    for (int i = t; i < N; i += Threads) n += g.boundary[i] != 0;
    add(&edge, n);
    syncAll();
    if (!t) {
        g.edge = load(&edge);
        if (load(&invalid)) g.count = -1;
    }
}

// 边界带内的丘陵、山脉会立即改变后续格的邻山数。块内并行收集，逐图按列串行决定，
// 只在地图间并行抽签；CPU 按相同顺序重放变更并按原编号顺序补足内陆火山。
kernel void borderVolcanoes(device Areas *areas [[buffer(0)]], device const Snapshot *input [[buffer(1)]],
                            device Geography *output [[buffer(2)]],
                            device const Tables *table [[buffer(3)]], constant int &age [[buffer(4)]],
                            uint group [[threadgroup_position_in_grid]],
                            uint tid [[thread_index_in_threadgroup]]) {
    const int t = int(tid);
    device auto &g = output[group];
    const device auto &s = input[group];
    // MSL 不支持 double。系数化为整数比；整除时原版浮点可能向下舍入。
    // 由整组一起退出，CPU 从分洲后接续；非整除的最小间隔为 1/(10*N)。
    const int den = max(1, g.land) * 10, num = g.edge * ((8 - age) * 75);
    if (num && (num * 7 % den == 0 || num * 10 % den == 0 || num * 15 % den == 0)) {
        if (!t) g.changes = ReplayBorder;
        return;
    }
    // 低两位是边界环，位 2 记录山脉，位 3 表示三环内已有火山。
    threadgroup B flags[N + 1];
    threadgroup unsigned short list[N];
    threadgroup Selection chosen;
    if (!t) flags[N] = 0;
    for (int i = t; i < N; i += Threads) flags[i] = g.boundary[i] | (s.elevation[i] == 2 ? 4 : 0);
    syncAll();
    for (int j = t; j < ((N + Threads - 1) / Threads) * Threads; j += Threads) {
        const int i = tile(j);
        chosen.record(j, j < N && s.land[i] &&
                             (g.boundary[i] || (s.elevation[i] == 2 && g.continent[i] >= 0)));
    }
    chosen.scan(t);
    for (int j = t; j < N; j += Threads) {
        int p = chosen.rank(j);
        if (p) list[p - 1] = tile(j);
    }
    syncAll();
    if (!t) {
        const int bound1 = num * 7 / den, bound2 = num * 10 / den, bound3 = num * 15 / den;
        // 43 个大陆编号的洗牌长度固定，包含最后一次上界为 1 的抽取。
        U state = advance(s.climateState, table->draws[43]);
        U calls = s.calls[4] + 43;
        int kept = 0;
        for (int k = 0; k < chosen.count; ++k) {
            const int i = list[k];
            const int mask = flags[i];
            if (mask & 8) continue;
            const Neighbors near(i);
            int ct = 0;
#pragma unroll
            for (int dir = 0; dir < Side; ++dir) ct += flags[near.v[dir]] & 4;
            if (ct == 6 * 4) continue;
            const int d = mask & 3;
            if (!d) {
                if (!ct || ct == 2 * 4 || ct == 3 * 4) list[kept++] = i | Inland;
                continue;
            }
            ++calls;
            if (!draw(state, d == 1 ? bound1 : d == 2 ? bound2 : bound3)) {
                list[kept++] = i | Erupt;
                flags[i] |= 4;
                // 只阻挡三环。CPU 重放火山时再标记第四环，供内陆补足阶段读取。
                const int row = i / W, x = i % W;
                for (int v = max(-3, -row); v <= min(3, H - 1 - row); ++v) {
                    const int y = row + v;
                    const int col = x + (y >> 1) - (row >> 1) + W;
                    for (int u = max(-3, -3 - v); u <= min(3, 3 - v); ++u)
                        flags[y * W + (col + u) % W] |= 8;
                }
                continue;
            }
            ++calls;
            if (draw(state, 100) < (d == 1 ? 42 : d == 2 ? 24 : 6)) {
                if (!(mask & 4)) list[kept++] = i | Mountain;
                flags[i] |= 4;
                continue;
            }
            ++calls;
            if (draw(state, 100) < (d == 1 ? 50 : d == 2 ? 40 : 30)) {
                list[kept++] = i | Hill;
                flags[i] &= ~4;
            }
        }
        g.state = state;
        g.calls = calls;
        g.changes = kept;
    }
    syncAll();
    // 后续只使用有效前缀，统一内存无需为传输清零整张动作表。
    for (int i = t; i < g.changes; i += Threads) g.actions[i] = list[i];
}
