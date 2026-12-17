#pragma once
#include "../internal.hpp"
namespace seedlab {
struct Field {
    int height, width, stride, spacing;
    Layer z;
    std::array<int, 256> hist{};
    Ints xbase, xfrac, ybase, yfrac;
    Field(const Grid &, int h, int grain);
    enum class Edge { wrap, open, polar };
    void fill(Random &, Edge = Edge::wrap, int grain = 0);
    void recount();
    int quant(int pct) const;
    void sample(Layer &) const;
    void ridge(Random &, int plates, int ridge_weight, int field_weight, bool noise = true);
};

// 地图脚本决定最初的海陆、海拔及少量下游参数。每个引擎只构造一次生成器。
class MapGenerator {
  public:
    struct Rules {
        int large_lakes;
        bool restrict_lake_sources;
        int major_fertility;
        bool lower_coastal_peaks;
        int water_luxuries;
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
    void tectonics(Map &, Random &, int age, int extra, int ridge_weight, int field_weight);

  private:
    Field hills, peaks;
    Ints pending;
    virtual void plots(Map &, Random &) = 0;
    void climate(Map &, Random &);
};
std::unique_ptr<MapGenerator> create_lakes(const Grid &, const Config &);
std::unique_ptr<MapGenerator> create_pangaea(const Grid &, const Config &);
} // 命名空间 seedlab
