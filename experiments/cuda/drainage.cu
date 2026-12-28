// 边界动作完成后，内陆补足只会在已有山峰上标记火山，不再改变高度。
// 此处不推进地图随机流。重放临界值、逆向河道仍在 CPU 准备静态层。
GPU_KERNEL void riverInputs(Areas *, const Snapshot *input, Geography *output) {
    const int t = int(threadIdx.x);
    auto &g = output[blockIdx.x];
    if (g.changes == ReplayBorder) return;
    const auto &s = input[blockIdx.x];
    __shared__ int parent[N];
    __shared__ unsigned short code[N + 1];
    if (!t) code[N] = 40;
    for (int i = t; i < N; i += Threads) code[i] = s.elevation[i];
    barrier();
    // 每格至多一个动作，内陆候选不改变海拔。
    for (int k = t; k < g.changes; k += Threads) {
        int action = g.actions[k];
        if (action < Inland) code[action % ActionStep] = action < Mountain ? 1 : 2;
    }
    barrier();
    for (int i = t; i < N; i += Threads) {
        const int e = code[i];
        const int h = s.land[i] ? e + 2 : 1;
        const int type = !s.land[i] ? 0 : e == 2 ? 2 : 1;
        // 低 8 位为六邻评分贡献，第 8/11 位分别为水、湖；高两位存连通类别。
        code[i] = h + 4 * (s.biome[i] == 4 && !e) + (!s.land[i] << 8) + (g.lake[i] << 11) + (type << 14);
    }
    barrier();
    for (int i = t; i < N; i += Threads) {
        const Neighbors near(i);
        const int type = code[i] >> 14;
        int sum = 0, p = i;
#pragma unroll
        for (int d = 0; d < Side; ++d) {
            const int j = near.v[d];
            sum += code[j] & 0x3fff;
            if (d >= 1 && d <= 3 && j < p && type == code[j] >> 14) p = j;
        }
        // 陆地沙漠平地的额外 4 点仅影响邻格。最坏角落也只有四条越界边。
        int height = code[i] & 255;
        if (height > 4) height -= 4;
        g.riverScores[i] = height * 20 + (sum & 255);
        g.riverZones[i] = ((sum & (7 << 8)) ? 0x4000 : 0) | ((type == 1 && sum >> 11) ? 0x8000 : 0);
        parent[i] = p;
    }
    barrier();
    for (int i = t; i < N; i += Threads) {
        int r = i;
        while (parent[r] != r) r = parent[r];
        code[i] = (code[i] & 0xc000) | r;
    }
    barrier();
    for (int i = t; i < N; i += Threads) {
        const Neighbors near(i);
#pragma unroll
        for (int d = 1; d <= 3; ++d) {
            const int j = near.v[d];
            if (j < N && code[i] != code[j] && (code[i] >> 14) == (code[j] >> 14))
                merge(parent, code[i] & 0x1fff, code[j] & 0x1fff);
        }
    }
    barrier();
    for (int i = t; i < N; i += Threads) {
        int r = code[i] & 0x1fff;
        while (parent[r] != r) r = parent[r];
        code[i] = r;
    }
    barrier();
    for (int i = t; i < N; i += Threads) parent[i] = 0;
    barrier();
    for (int i = t; i < N; i += Threads) atomicAdd(parent + code[i], 1);
    barrier();
    for (int i = t; i < N; i += Threads)
        g.riverZones[i] |= code[i] == i ? ActionStep + parent[i] : code[i];
}
