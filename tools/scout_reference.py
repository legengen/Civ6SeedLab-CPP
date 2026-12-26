"""单次采集进程。只读本机 XP2 脚本、游戏缓存和外部 Seed Scout 源码。"""
from contextlib import closing
import hashlib
import json
import sqlite3
from pathlib import Path
import sys

from audit_lakes import MAP_SCRIPTS

# 两个 XP2 入口在 GetMapInitData 中明确关闭水平环绕。
OPEN_MAPS = {"inlandsea", "tiltedaxis"}


# 按游戏行序拼接四张类型表的键名（换行分隔，排除可选的末项地脉）。
TYPE_HASH = "310ba8c98da35d2e8f02c4b1a821f8b74a6ba09fa4eb9c6c2d849294bb23ad3f"


# 主程序注册的 ipairs 与单独启动 HavokScript 的默认实现不同。见《原生参考对照》。
# 在地图入口之前恢复全局行为，查表时不触发 __index，也不把 false 当作缺项。
GAME_ITERATION = """
local function advance(t, i)
    i = i + 1
    local v = rawget(t, i)
    if v ~= nil then return i, v end
end
function ipairs(t)
    return advance, t, rawget(t, 0) == nil and 0 or -1
end
local function keys(t)
    local s = ""
    for i, v in ipairs(t) do s = s .. i end
    return s
end
assert(keys({false, true}) == "12")
assert(keys({[0]=false, [1]=true, [3]=true}) == "01")
assert(keys({[0]=0, [2]=1}) == "0")
assert(keys(setmetatable({1}, {__index={[0]=1, [2]=1}})) == "1")
"""
ITERATION_HASH = hashlib.sha256(GAME_ITERATION.encode()).hexdigest()


def check_database(session, ley):
    keys = []
    for table in ("Terrains", "Features", "Resources", "Continents"):
        names = [r[table[:-1] + "Type"] for r in session.gi.rows(table)]
        if table == "Resources" and names[-1] == "RESOURCE_LEY_LINE":
            names.pop()
        keys.extend(names)
    if session.data_profile != "vanilla" or hashlib.sha256("\n".join(keys).encode()).hexdigest() != TYPE_HASH:
        raise ValueError("缓存中的地形、地貌、资源或大陆表与原版 XP2 编号不符")
    if (session.gi.index_of("Resources", "RESOURCE_LEY_LINE") == 54) != bool(ley):
        raise ValueError("地脉配置与游戏缓存不符，请使用匹配的秘密结社设置生成缓存")


def check_map_trace(seed, trace, end):
    # 逐条核对采集端的状态，避免把宿主漏记调用误判为 C++ 多抽了随机数。
    state = seed & 0xffffffff
    for i in range(end):
        state = (state * 1103515245 + 12345) & 0xffffffff
        if trace[i][0] != "map" or trace[i][5] != state:
            raise RuntimeError(f"参考端地图随机流在第 {i + 1} 次调用处不连续，请单独重新采集")


def capture(root, game, case, leader_values_file=None):
    # 一个进程只运行一次 Session。由外部项目自行校验和加载游戏运行库。
    base = root / "seedscout" / "mapgen"
    sys.path[:0] = [str(base), str(base / "setup")]
    import env
    import resolve_players
    import leader_values
    from session import Session

    class GameSession(Session):
        def build_lua(self):
            super().build_lua()
            self.L.run(GAME_ITERATION, name="=seedlab_xp2_iteration")

    paths = env.configure(game_dir=game)
    db = paths.require("gameplay_db")
    inputs = {"gameplay": db, "configuration": paths.require("config_db"), "gamecore": paths.gamecore_dll(),
              "havok": str(Path(paths.bin_dir()) / "HavokScript_FinalRelease.dll")}
    hashes = {k: env.sha256_file(v) for k, v in inputs.items()}
    # 从游戏种子单独推导名单。不把 C++ 的抽签结果或坐标交给参考端。
    values, source = leader_values.auto(db, explicit=leader_values_file)
    if leader_values_file:
        # 只读取名单顺序。不能复用存档中的已分配席位或起点。
        expected_pool = {leader for leader, _, _ in leader_values.db_leaders(db)}
        pool = [v for v in values if v not in leader_values.RANDOM_ENTRIES]
        if len(pool) != len(expected_pool) or set(pool) != expected_pool:
            raise ValueError("领袖池与 XP2 游戏库不一致，不能用于对照")
        hashes["leader_values"] = hashlib.sha256("\n".join(values).encode()).hexdigest()
    slots = [{"leader": None if case["leader"] == "RANDOM" else case["leader"], "human": True}]
    slots.extend({"leader": None} for _ in range(case["ai"]))
    data = resolve_players.Data(db)
    variants = "exclude_wonders" in case or "exclude_city_states" in case
    excluded_cities = case.get("exclude_city_states", [])
    players = resolve_players.resolve(case["game_seed"], slots, case["minors"], data, values, excluded=excluded_cities)
    game_cfg = {}
    if variants:
        # 传原版配置键，不改 Lua 脚本，不用 C++ 的奇观位置和城邦抽签结果。
        with closing(sqlite3.connect(Path(db).as_uri() + "?mode=ro", uri=True)) as conn:
            features = conn.execute("SELECT FeatureType,NaturalWonder FROM Features ORDER BY rowid").fetchall()
        names = {i: key for i, (key, natural) in enumerate(features) if natural}
        game_cfg["EXCLUDE_NATURAL_WONDERS"] = [names[i] for i in case.get("exclude_wonders", [])]
        game_cfg["EXCLUDE_CITY_STATES"] = excluded_cities
    size = {0: "DUEL", 1: "TINY", 2: "SMALL", 3: "STANDARD", 4: "LARGE", 5: "HUGE"}[case["size"]]
    opts = {k: case[k] for k in ("temperature", "world_age", "rainfall", "sea_level", "resources", "start")}
    # 独立 DLC 必须选择带 XP2 后缀的入口，公用脚本仍按 XP2 解析。
    pack, script = MAP_SCRIPTS[case["map"]]
    # 参考宿主默认构造环形世界，必须在建邻接表之前应用脚本的初始化参数。
    from unittest.mock import patch
    import session
    world_type = session.World
    wrap = case["map"] not in OPEN_MAPS

    def make_world(*args, **kwargs):
        kwargs["wrap_x"] = wrap
        return world_type(*args, **kwargs)

    with patch.object(session, "World", make_world):
        s = GameSession("XP2:" + script, "MAPSIZE_" + size, case["seed"], case["game_seed"],
                        map_cfg=opts, game_cfg=game_cfg, players=players, city_state_defaults="config_db",
                        post_mods="none", native_fractal=True)
    if s.world.wrap_x != wrap:
        raise RuntimeError("参考端东西边界未使用脚本的环绕配置")
    expected = Path(paths.game_path("DLC")) / pack / "Maps" / script
    if not expected.samefile(s.script_path):
        raise ValueError(f"参考端未载入预期的 {pack} 入口 {script}")
    check_database(s, case["ley"])
    result = s.run()
    if result["error"] or result["stage"] != "done" or s.pre_asp is None or not s.frac_host.native_draws:
        raise RuntimeError(f"原生生成未完成或缺少出生前快照：{result}")
    if s.unimpl or s.approx:
        raise RuntimeError(f"遇到未实现或近似接口：{s.unimpl} {s.approx}")
    if any(env.sha256_file(v) != hashes[k] for k, v in inputs.items()):
        raise RuntimeError("生成期间游戏或缓存发生变化")
    hashes["iteration"] = ITERATION_HASH
    hashes["script"] = env.sha256_file(s.script_path)
    hashes["includes"] = {Path(p).name: env.sha256_file(p) for p in sorted({p for _, p in s.include_log if p})}
    hashes["session"] = env.sha256_file(base / "session.py")
    grid, split = s.pre_asp
    # C++ 的出生随机流止于陆地文明写回，后续具体城邦的偏好分配和村庄不在范围内。
    end = next(n for label, n, _ in s.stage_marks if label == "StartPositioner.DivideMapIntoMinorRegions")
    trace = s.rng.trace
    if not 0 < split <= end <= len(trace):
        raise RuntimeError("参考端阶段标记异常")
    check_map_trace(case["seed"], trace, end)
    shifts = [[row[3], row[1], row[4]] for row in trace[:split] if "Shift" in (row[3] or "")]
    starts = s.setup.start_plot
    layers = {name: grid[name].tolist() for name in ("terrain", "continent", "feature", "coastal_lowland", "resource",
                                                      "river_w_flow", "river_nw_flow", "river_ne_flow")}
    layers.update(width=s.world.W, height=s.world.H, calls=split, state=trace[split - 1][5],
                  leaders=[p["leader"] for p in players["majors"]],
                  fertility=s.fertility_snapshots["after_DivideMapIntoMajorRegions"].tolist(),
                  seats=[starts[i] for i in s.setup.major_ids],
                  minors=sorted(starts[i] for i in s.setup.minor_ids if i in starts),
                  start_resource=s.world.resource.tolist(), start_calls=end - split, start_state=trace[end - 1][5])
    metadata = {"wrap_x": wrap, "sha256": hashes, "leader_values": source["source"], "native_draws": s.frac_host.native_draws,
                "seconds": result["seconds"], "shifts": shifts, "stubs": sorted(s.stubs)}
    if variants:
        if s.cfg_reads.get("game:EXCLUDE_NATURAL_WONDERS") != game_cfg["EXCLUDE_NATURAL_WONDERS"]:
            raise RuntimeError("地图脚本未读取自然奇观排除名单")
        metadata.update(city_states=data.city_states, excluded=game_cfg,
                        selection_rolls=sum(t[3] == "Natural Wonder Selection Roll" for t in trace[:split]))
        layers.update(minor_keys=[p["civ"] for p in players["minors"]],
                      minor_seats=[starts[i] for i in s.setup.minor_ids],
                      game_state=players["game_rng_after_resolution"]["seed"])
    return {"case": case, "layers": layers, "source": metadata}


if __name__ == "__main__":
    json.dump(capture(Path(sys.argv[1]), sys.argv[2], json.load(sys.stdin), *sys.argv[3:]), sys.stdout, separators=(",", ":"))
