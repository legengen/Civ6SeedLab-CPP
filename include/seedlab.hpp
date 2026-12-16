#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>
namespace seedlab {
using Byte = std::uint8_t;
using Layer = std::vector<Byte>;
struct Config {
    int size = 5, temperature = 3, world_age = 1, rainfall = 3, sea = 2;
    int resources = 3, start = 3;
    bool ley = true;
};
struct Wonder {
    int id{};
    std::array<int, 4> plots{};
    int length{};
    std::span<const int> tiles() const { return {plots.data(), static_cast<std::size_t>(length)}; }
};
struct Rim {
    int land{}, hills{}, woods{}, rainforest{}, wood_hills{};
    int forest() const { return woods + rainforest; }
};
struct Map {
    int width{}, height{};
    // 每个单格图层的有效区间是 [0, width*height)，末尾两项用于兼容一基写入和越界哨兵。
    Layer land, elevation, biome, feature, lake, wet, fresh, boundary, wonder;
    std::vector<std::int16_t> continent;
    std::vector<std::int8_t> rivers;
    std::vector<Wonder> wonders;
    std::vector<int> continent_ids, volcanoes;
    std::array<std::uint32_t, 13> calls{};
    std::uint32_t state{};
    // 奇观阶段结束时这两层为空，调用 populate 后才有值。-1 表示无资源或非低地。
    std::vector<std::int8_t> resource, lowland;
    std::array<std::uint32_t, 5> resource_calls{};
    std::uint32_t resource_state{};
    int count() const { return width * height; }
    const Wonder *find(int id) const;
    int distance(int i, int j) const;
};
std::string_view wonder_name(int id);
std::string_view resource_name(int id);
char resource_group(int id);
class Engine {
  public:
    explicit Engine(Config config = {});
    ~Engine();
    Engine(Engine &&) noexcept;
    Engine &operator=(Engine &&) noexcept;
    // 引擎持有结果。下次生成会覆盖同一块内存，跨轮保存时请复制所需字段。
    const Map &generate(std::int32_t seed);
    // 从当前地图的奇观检查点继续生成天然资源，同一轮重复调用不会重复抽取。
    const Map &populate();
    Rim rim(const Wonder &wonder) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // 命名空间 seedlab
