// 主机与设备 共用的布局，只使用定长数组及 8、16、32 位整数。实验故意限定为巨大千湖。
namespace lakes {
using U = unsigned;
using B = unsigned char;
constexpr int W = 106, H = 66, N = W * H, Threads = 256;
constexpr int Small = 64 * 33, Large = 128 * 65, Plots = Small + 2 * Large;
constexpr int Plates = 13, Sites = 128 * 64;
struct Jump {
    U a, b;
};
struct Tables {
    Jump draws[Large + 1], ridge[Sites];
    // 纬度阈值包含 256；这里保留整型。方向表 0 表示原点，其余为实际方向加一。
    int zones[H][5];
    B directions[321 * 129];
};
struct Center {
    int x, y, bias, dir, strength;
};
struct Noise {
    B z[129 * 65];
};
struct Work {
    Center centers[2][Plates];
    U ridgeStart[2], ridgeEnd, ridgeCalls, base[5];
    Noise noise[5];
    B samples[5][N];
    int cut[5][5];
};
struct Snapshot {
    U calls[5], coastState, lonelyState, climateState;
    B land[N + 2], elevation[N + 2], biome[N + 2];
};
// 大陆分区复用气候阶段已经不用的设备工作区，不回传连通块和 BFS 队列。
constexpr int Continents = 6;
struct Areas {
    short root[N], size[N];
    int x[N], y[N];
    int anchor[Continents], divisions[Continents], groups;
};
// 每格至多一条操作。低 13 位存格号，高位存动作；回传顺序即原脚本列序。
constexpr int ActionStep = 1 << 13;
// 边界概率恰逢双精度舍入临界时，CPU 从分洲之后继续，不读取动作表。
constexpr int ReplayBorder = -1;
static_assert(N < ActionStep);
enum Action { Hill = 0, Mountain = ActionStep, Erupt = 2 * ActionStep, Inland = 3 * ActionStep };
struct Geography {
    int land, edge, count, changes;
    U calls, state;
    unsigned short actions[N];
    signed char continent[N + 2];
    B lake[N], boundary[N];
};
} // 命名空间 lakes
