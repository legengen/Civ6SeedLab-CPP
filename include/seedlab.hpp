#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace seedlab {
using Byte = std::uint8_t;
using Layer = std::vector<Byte>;
enum class MapScript {
    Lakes,
    Pangaea,
    Highlands,
    Wetlands,
    SevenSeas,
    Continents,
    ContinentsIslands,
    SmallContinents,
    Fractal,
    Primordial,
    InlandSea,
    IslandPlates,
    SplinteredFractal,
    Terra,
    TiltedAxis,
    Shuffle,
    Archipelago
};
struct MapInfo {
    MapScript script;
    std::string_view key, name;
};
std::span<const MapInfo> map_scripts();
const MapInfo &map_info(MapScript);
bool wraps_x(MapScript);
MapScript parse_map_script(std::string_view);
// 编号与原版 Map.GetMapSize() 一致。AI 数不含玩家，城邦单独计数。
struct MapSize {
    int id;
    std::string_view name;
    int width, height, ai, max_ai, minors, max_minors, continents, wonders;
};
std::span<const MapSize> map_sizes();
const MapSize &map_size(int id);
struct Config {
    int size = 5, temperature = 3, world_age = 1, rainfall = 3, sea = 2;
    int resources = 3, start = 3;
    bool ley = true;
    MapScript script = MapScript::Lakes;
    std::uint64_t excluded_wonders = 0; // XP2 地貌编号位；空集沿用原版随机池。
};
struct Wonder {
    int id{};
    std::array<int, 4> plots{};
    int length{};
    std::span<const int> tiles() const { return {plots.data(), static_cast<std::size_t>(length)}; }
};
struct Map;
struct Rim {
    int land{}, hills{}, woods{}, rainforest{}, wood_hills{};
    int woods_hills{}, grass_woods_hills{};
    std::array<int, 7> biomes{};
    int forest() const { return woods + rainforest; }
    void add_land(const Map &, int tile);
};
struct Map {
    MapScript script = MapScript::Lakes;
    // 连通判定时的统计，早于板块和扩湖。无重试阶段的脚本保留默认值。
    struct Landmass {
        int attempts{}, land{}, largest{};
    } landmass;
    int width{}, height{};
    int effective_rainfall{}; // 1–3 为实际档位；随机地图脚本用 4 表示十一档植被偏移。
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
    // 静态坐城资格，不涉及已建城市距离和所有权。供批量聚类与地块详情共用。
    bool can_settle(int i) const;
};
std::string_view wonder_name(int id);
std::string_view resource_name(int id);
char resource_group(int id);
struct Leader {
    std::string_view key, name, civilization, civilization_name;
};
std::span<const Leader> leader_pool();
const Leader &find_leader(std::string_view name);
struct CityState {
    std::string_view key, name, category;
};
std::span<const CityState> city_state_pool();
struct CityAssignment {
    // 按参局名单逐席对应，不能与选址顺序 minor_starts 按下标拼接。
    std::vector<CityState> roster;
    std::vector<int> seats;
    std::uint32_t game_state{};
};
struct StartConfig {
    // RANDOM 表示玩家也参加抽签，固定领袖不消耗玩家抽签的随机数。
    std::string leader;
    std::int32_t game_seed = 93300000;
    // -1 随地图尺寸确定，AI 个数不含玩家。
    int ai = -1, minors = -1;
};
struct StartResult {
    std::vector<Leader> leaders;
    // 陆地候选按分区顺序排列，seats 则与完整领袖名单逐席对应，含海洋席位。
    std::vector<int> land_starts, seats, minor_starts, major_fallback, minor_fallback;
    std::vector<std::int8_t> estimated_resource;
    int ocean_start = -1, player_ties = 0;
    std::uint32_t state{}, calls{}, roster_state{};
    // 探针需保留原始坐标，但不能推荐城邦与主文明同格的回退结果。
    bool overlapping_starts = false;
    int player() const { return seats.empty() || overlapping_starts ? -1 : seats.front(); }
};
// 可选诊断快照。普通扫描不复制这些图层。
struct StartTrace {
    std::vector<std::uint16_t> flags, minor_flags;
    std::vector<std::int16_t> fertility, minor_fertility;
    std::vector<std::int8_t> prepared;
    std::uint32_t prepared_state{}, assigned_state{};
    std::uint32_t roster_state{}; // 抽完随机领袖后的游戏流，与开局补偿使用的地图流分开。
};
// 未改良地块的六项产出，依次为粮食、生产力、金币、科技、文化、信仰。
using TileYield = std::array<int, 6>;
struct TileInfo {
    TileYield base{}; // 地形、地貌和奇观邻接。不含资源，可复用到不同资源层。
    std::array<Byte, 6> neighbors{}; // 六邻的奇观编号，越界和普通格为 0。
    bool fresh{}, river{}, coastal{}, by_lake{}, settle{};
    TileYield yields(int resource, bool visible_only = false) const;
};
class Engine {
  public:
    explicit Engine(Config config = {});
    ~Engine();
    Engine(Engine &&) noexcept;
    Engine &operator=(Engine &&) noexcept;
    // 引擎持有结果。下次生成会覆盖同一块内存，跨轮保存时请复制所需字段。
    const Map &generate(std::int32_t seed);
    // 显式掩码仅覆盖本次调用，不改变配置中的生成池。
    const Map &generate(std::int32_t seed, std::uint64_t excluded_wonders);
    // 从当前地图的奇观检查点继续生成天然资源，同一轮重复调用不会重复抽取。
    const Map &populate();
    // 同一张图改资源设置时，回到补充地貌完成后的随机数检查点。
    const Map &populate(int resources, int start, bool ley);
    // 仅在 generate 后、完整资源生成前调用。回调只读海陆奢侈层，不得重入引擎。
    // 通过时完成正常的 populate；淘汰时清空资源层，仍可用 populate 从检查点重算。
    bool populate_if_luxuries(const std::function<bool(const Map &)> &accept);
    // 自动生成天然资源，返回独立结果。同图可以换游戏种子或人数重复预测。
    StartResult predict_starts(const StartConfig &, StartTrace *trace = nullptr);
    // 仅在已生成天然资源后使用。允许多个线程同时读取同一张地图。
    StartResult predict_prepared(const StartConfig &, StartTrace *trace = nullptr) const;
    // 只按玩家格号提前淘汰。谓词须为纯函数，可能检查多个候选；通过时仍完整计算城邦。
    std::optional<StartResult> predict_if_player(const StartConfig &, const std::function<bool(int)> &accept);
    // 仅对当前地图的完整开局按需分配身份；排除位对应 city_state_pool() 的定义次序。
    CityAssignment predict_cities(const StartResult &, std::uint64_t excluded = 0) const;
    Rim rim(const Wonder &wonder) const;
    // 各格一至四环的连续邻位。越界哨兵大于等于地图格数，视图随引擎销毁失效。
    using Rings = std::array<std::int16_t, 60>;
    std::span<const Rings> neighborhoods() const;
    // 规则与开局补偿共用地块产出模型，查询不消耗随机数。
    bool fresh_water(int tile) const;
    // 资源阶段完成后查询，不参与出生补偿和地图抽签。
    TileInfo tile_info(int tile) const;
    std::array<int, 2> tile_yields(int tile, int resource) const;

  private:
#ifdef SEEDLAB_GPU_PROBE
    friend struct GpuBridge; // 仅实验探针可从气候检查点接续；不对外开放导入任意地图。
#endif
    std::optional<StartResult> predict_filtered(const StartConfig &, StartTrace *,
                                                const std::function<bool(int)> &) const;
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // 命名空间 seedlab
