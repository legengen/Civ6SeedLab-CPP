#pragma once
#include "../internal.hpp"
namespace seedlab {
struct Field {
    int height, width, stride, spacing;
    Layer z;
    std::array<int, 256> hist{};
    Ints xbase, xfrac, ybase, yfrac;
    Field(const Grid &, int h, int grain);
    Field(int w, int h, int field_height, int grain);
    enum class Edge { wrap, open, polar };
    // 共用原始方向表；无方向的零向量用 -1 表示，设备表再整体偏移一位。
    static const std::array<std::int8_t, 321 * 129> bearings;
    void fill(Random &, Edge = Edge::wrap, int grain = 0, bool histogram = true);
    void recount();
    void continental(Random &, Field &rift, int grain, int rift_grain);
    int quant(int pct) const;
    void sample(Layer &, int columns = 0) const;
    int threshold(Layer &, int cutoff, int margin) const;
    void ridge(Random &, int plates, int ridge_weight, int field_weight, bool noise = true);
};

// 仅对 64×32 和 128×64 高度场加速。重抽中心时横坐标没有减半行，
// 因此中心还原为列号后最大为 127 + 31，列差范围是 [-127, 158]。
struct DistanceTables {
    // 每一行记录同列连续 128 个相对纵坐标，按中心行奇偶分类。
    std::array<Byte, 286 * 2 * 128> dirs{}, dist{};
    DistanceTables() {
        for (int delta = -127; delta <= 158; ++delta)
            for (int parity = 0; parity < 2; ++parity)
                for (int k = 0; k < 128; ++k) {
                    const int i = ((delta + 127) * 2 + parity) * 128 + k;
                    const int dx = delta + ((parity + k - 64) >> 1), dy = 64 - k;
                    if (std::abs(dx) <= 160) {
                        dirs[i] = Byte(1 + Field::bearings[(dx + 160) * 129 + dy + 64]);
                        dist[i] = Byte(norm(dx, dy));
                    }
                }
    }
};
inline const DistanceTables &ridge_distances() {
    static const DistanceTables table;
    return table;
}

// 内海局部采样框与椭圆边界由 CPU 和设备计划共用，避免设备端浮点误差。
struct InlandBasin {
    int left, bottom, width, height, cx, cy;
    double rx, ry;
    InlandBasin(int w, int h);
    bool interior(int x, int y) const;
};

// 地图脚本决定最初的海陆、海拔及少量下游参数。每个引擎只构造一次生成器。
class MapGenerator {
  public:
    enum class Rivers { inland, coast, dense };
    struct Rules {
        int large_lakes;
        bool restrict_lake_sources;
        int major_fertility;
        bool lower_coastal_peaks;
        int water_preset = 3; // XP2 的 iWaterLux，控制陆地奢侈配额和两类海上资源。
        int boundary_age = 0; // 0 表示按用户给定的世界年龄换算。
        Rivers rivers = Rivers::inland;
        int marsh = 3, jungle = 40, forest = 18, oasis = 1;
        double water_bonus = 1.25;
        bool recalculate_after_wonders = false;
        int major_margin = 15;
        int minor_fertility = 50;
        bool default_resource_start = false;
        bool water_map = false;
    };
    // 地图脚本只描述需要的构造步骤。初始海陆和抽数可在此交给设备；高地已自带海拔。
    struct Relief {
        double age{};
        int extra{}, ridge{}, weight{}, ratio{}, scale = 2;
        bool islands{};
        // 先做完整的浮点加减，再按原脚本截断；不能预先把 1.25 等年龄取整。
        std::array<int, 6> percentiles() const {
            return {int(28 - age),
                    int(28 + age),
                    int(72 - age),
                    int(72 + age),
                    int(91 - 2 * age - extra),
                    int(97 - age - extra)};
        }
        int plates() const { return int(9 * scale * (age < 3 ? .75 : age > 3 ? 1.5 : 1.)); }
    };
    // 不同气温分别缓存纬度阈值，随机脚本可能在相邻种子间切换气温。
    struct Latitude {
        int snow, tundra, grass, bottom, top;
    };
    static Latitude latitude(int height, int y, int temperature, bool primordial);
    const Rules rules;
    virtual ~MapGenerator() = default;
    void generate(Map &, Random &);
    Relief prepare_land(Map &, Random &);
    static std::unique_ptr<MapGenerator> create(const Grid &, const Config &);

  protected:
    MapGenerator(const Grid &, const Config &, Rules);
    const Grid &grid;
    const Config cfg;
    std::array<Layer, 3> bytes;
    void shift(Layer &);
    int largest_landmass(const Layer &);
    void lonely_mountains(Map &, Random &, int ratio);
    void tectonics(Map &, Random &, const Relief &);
    Field::Edge edge() const { return grid.wrap ? Field::Edge::wrap : Field::Edge::open; }

  private:
    Field hills, peaks;
    std::array<std::vector<Latitude>, 3> latitudes;
    Ints coast_input, coast_neighbors;
    Ints pending;
    virtual Relief plots(Map &, Random &) = 0;
    void climate(Map &, Random &);
};
std::unique_ptr<MapGenerator> create_atlas(const Grid &, const Config &);
std::unique_ptr<MapGenerator> create_inland_sea(const Grid &, const Config &);
std::unique_ptr<MapGenerator> create_lakes(const Grid &, const Config &);
std::unique_ptr<MapGenerator> create_pangaea(const Grid &, const Config &);
std::unique_ptr<MapGenerator> create_highlands(const Grid &, const Config &);
} // 命名空间 seedlab
