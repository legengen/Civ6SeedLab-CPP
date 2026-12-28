// 主机、NVRTC 和 Metal 共用固定步长；只有前 width*height 格及两个哨兵有效。
// 线程组暂存区按当前脚本的真实尺寸编译，不把容量当作地图大小。
namespace mapgpu {
using U = unsigned;
using B = unsigned char;
constexpr int MaxHeight = 66, Capacity = 106 * MaxHeight, MaxContinents = 6, Threads = 256;
constexpr int Small = 64 * 33, OpenSmall = 65 * 33, Large = 128 * 65, OpenField = 129 * 65;
constexpr int MaxPlates = 40, Sites = 128 * 64;
constexpr int JumpBlock = 256, Blocks = Sites * MaxPlates / JumpBlock;
#ifdef SEEDLAB_METAL
// 每线程计算连续八个纵向采样点，整组覆盖整数列。最小山脊场为 64×32。
constexpr int RidgeSpan = 8;
#else
constexpr int RidgeSpan = 1;
#endif
struct Jump {
    U a, b;
};
// 入口不同，但同一批内无需为脚本单独编译。随机地图的构造参数按种子携带。
enum Entry { Layers, Land, Plateau, Basin };
enum Blend { BelowSeparated, AboveSeparated, AddLand, RemoveLand };
struct Overlay {
    int height, grain, cutoff, blend;
};
struct Relief {
    int plates, ridge, weight, ratio, islands;
    int hills[5], summit;
};
struct Plan {
    int entry, temperature, boundaryAge, directionDraw, lowerPeaks, coastRange, primordial, radial;
    int localWidth, localHeight;
    Overlay layers[3];
    Relief relief;
};
struct Tables {
    Jump draws[OpenField + 1], blocks[Blocks + 1];
    int zones[3][MaxHeight][5];
#ifdef SEEDLAB_METAL
    unsigned short slopes[286 * 2 * 128];
#else
    B directions[321 * 129];
#endif
    short basin[Capacity]; // -2 固定海域，-1 固定陆地，其余是局部场的取样下标。
    Plan plan;
};
struct Center {
#ifdef SEEDLAB_METAL
    int x, y, start;
    U corrections;
#else
    int x, y, bias, dir, strength;
#endif
};
struct Noise {
    B z[OpenField];
};
struct Work {
    Center centers[2][MaxPlates];
    U ridgeStart[2], ridgeEnd, ridgeCalls, base[5];
    Relief relief;
    int temperature, oceanGrain;
    Noise noise[5];
    B samples[5][Capacity];
    int cut[5][6];
};
struct Snapshot {
    U calls[5], coastState, lonelyState, climateState;
    U inputState;
    int attempts, landCount, largest;
    Relief relief;
    B land[Capacity + 2], elevation[Capacity + 2], biome[Capacity + 2];
};
// 大陆分区复用气候阶段已失效的工作区。
struct Areas {
    short root[Capacity], size[Capacity];
    int x[Capacity], y[Capacity];
    int anchor[MaxContinents], divisions[MaxContinents], groups;
};
constexpr int ActionStep = 1 << 13;
constexpr int ReplayBorder = -1;
static_assert(Capacity < ActionStep);
enum Action { Hill = 0, Mountain = ActionStep, Erupt = 2 * ActionStep, Inland = 3 * ActionStep };
struct Geography {
    int land, edge, count;
#ifdef SEEDLAB_METAL
    // 按列排序的静态候选，尚未执行动态抽签。
    int candidateCount;
    unsigned short candidates[Capacity];
#else
    // CUDA 返回已执行的动作与终态，或在整数临界值处要求 CPU 接续。
    int changes;
    U calls, state;
    unsigned short actions[Capacity];
#endif
    signed char continent[Capacity + 2];
    B lake[Capacity], boundary[Capacity];
#ifdef SEEDLAB_CUDA_DRAINAGE
    // 低 13 位为区域根或该根的面积，位 13 标记根，位 14、15 依次为临水和淡水。
    unsigned short riverZones[Capacity];
    B riverScores[Capacity];
#endif
};
} // 命名空间 mapgpu
