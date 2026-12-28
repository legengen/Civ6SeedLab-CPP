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
    void fill(Random &, Edge = Edge::wrap, int grain = 0);
    void recount();
    void continental(Random &, Field &rift, int grain, int rift_grain);
    int quant(int pct) const;
    void sample(Layer &) const;
    void ridge(Random &, int plates, int ridge_weight, int field_weight, bool noise = true);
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
    const Rules rules;
    virtual ~MapGenerator() = default;
    void generate(Map &, Random &);
    static std::unique_ptr<MapGenerator> create(const Grid &, const Config &);

  protected:
    MapGenerator(const Grid &, const Config &, Rules);
    const Grid &grid;
    const Config cfg;
    std::array<Layer, 3> bytes;
    void shift(Layer &);
    int largest_landmass(const Layer &);
    void lonely_mountains(Map &, Random &, int ratio);
    void tectonics(Map &, Random &, double age, int extra, int ridge_weight, int field_weight,
                   int plate_scale = 2, bool tectonic_islands = false);
    Field::Edge edge() const { return grid.wrap ? Field::Edge::wrap : Field::Edge::open; }

  private:
#ifdef SEEDLAB_CUDA_PROBE
    friend struct CudaProbe; // 复用原有的孤峰抽选顺序。
#endif
    Field hills, peaks;
    // 不同气温分别缓存纬度阈值，随机脚本可能在相邻种子间切换气温。
    struct Latitude {
        int snow, tundra, grass, bottom, top;
    };
    std::array<std::vector<Latitude>, 3> latitudes;
    Ints coast_input, coast_neighbors;
    Ints pending;
    virtual void plots(Map &, Random &) = 0;
    void climate(Map &, Random &);
};
std::unique_ptr<MapGenerator> create_atlas(const Grid &, const Config &);
std::unique_ptr<MapGenerator> create_inland_sea(const Grid &, const Config &);
std::unique_ptr<MapGenerator> create_lakes(const Grid &, const Config &);
std::unique_ptr<MapGenerator> create_pangaea(const Grid &, const Config &);
std::unique_ptr<MapGenerator> create_highlands(const Grid &, const Config &);
} // 命名空间 seedlab
