"""在本机重放 XP2 的陆地分席函数，比较席位及随机状态。需安装 lupa，仅读取可信游戏目录。"""
import argparse
import os
from pathlib import Path
import random
import sqlite3
import struct
import subprocess

from lupa.lua53 import LuaRuntime


# 只补足原版分席脚本调用的接口。地块来自探针，名单与准备阶段均不是本工具的验证对象。
ADAPTER = '''
function include() end
function print() end
function table.maxn(t) return #t end
function table.fill(x, n)
  local t = {}
  for i = 1, n do t[i] = x end
  return t
end
GameInfo = {}
for key, entries in pairs(Tables) do
  GameInfo[key] = function()
    local i = 0
    return function() i = i + 1; return entries[i] end
  end
end
TerrainBuilder = {}
function TerrainBuilder.GetRandomNumber(n)
  state = (1103515245 * state + 12345) & 0xffffffff
  return ((state >> 16) * n) >> 16
end
Map = {}
g_FEATURE_NONE = -1
g_TERRAIN_NONE = -1
function replay(w, rows, roster, spots, resources, initial)
  state = initial
  PlayerConfigurations = {}
  local obj = setmetatable({iNumMajorCivs = #roster, majorList = {}, majorStartPlots = {},
                            majorCopy = {}}, {__index = AssignStartingPlots})
  for i, civ in ipairs(roster) do
    obj.majorList[i] = i
    PlayerConfigurations[i] = {GetCivilizationTypeName = function() return civ end}
  end
  local cache = {}
  function Map.GetPlotXY(x, y, u, v)
    local ty = y + v
    local tx = (x + u + ty // 2 - y // 2) % w
    local k = ty * w + tx
    if k < 0 or k >= #rows.wet then return nil end
    if not cache[k] then
      cache[k] = {
        GetIndex = function() return k end,
        GetX = function() return tx end, GetY = function() return ty end,
        GetResourceCount = function() return resources[k+1] < 0 and 0 or 1 end,
        GetResourceType = function() return resources[k+1] end,
        GetTerrainType = function() return rows.terrain[k+1] end,
        GetFeatureType = function() return rows.feature[k+1] end,
        IsRiver = function() return rows.wet[k+1] ~= 0 end
      }
    end
    return cache[k]
  end
  for i, v in ipairs(spots) do
    local p = Map.GetPlotXY(v % w, v // w, 0, 0)
    obj.majorStartPlots[i], obj.majorCopy[i] = p, p
  end
  obj:__InitStartBias(false)
  local seats = {}
  for i, choices in ipairs(obj.playerStarts) do
    for _, plot in pairs(choices) do seats[i] = plot:GetIndex(); break end
  end
  return state, seats
end
'''


def load_lua(game, database):
    info = {}
    db = sqlite3.connect(database.resolve().as_uri() + '?mode=ro', uri=True)
    try:
        db.row_factory = sqlite3.Row
        civ = dict(db.execute('SELECT LeaderType, CivilizationType FROM CivilizationLeaders'))
        for key in ('Resources', 'Features', 'Terrains', 'StartBiasResources', 'StartBiasFeatures',
                    'StartBiasTerrains', 'StartBiasRivers'):
            info[key] = [dict(row) for row in db.execute(f'SELECT * FROM {key} ORDER BY rowid')]
    finally:
        db.close()
    lua = LuaRuntime(unpack_returned_tuples=True, register_eval=False, register_builtins=False)
    lua.globals().Tables = lua.table_from(info, recursive=True)
    lua.execute(ADAPTER)
    utils = (game / 'Base/Assets/Maps/Utility/MapUtilities.lua').read_text('utf8', errors='replace')
    lua.execute(utils[utils.index('function GetShuffledCopyOfTable'):utils.index('function IdentifyTableIndex')])
    script = (game / 'DLC/Expansion2/Maps/Utility/AssignStartingPlots.lua').read_text('utf8', errors='replace')
    lua.execute(script.replace('pFallback:table', 'pFallback'))
    return lua, civ


def read_start(data):
    pos = 0

    def word():
        nonlocal pos
        pos += 4
        return struct.unpack_from('<I', data, pos - 4)[0]

    def layer(kind='i'):
        nonlocal pos
        count = word()
        arr = struct.unpack_from(f'<{count}{kind}', data, pos)
        pos += count * struct.calcsize(kind)
        return list(arr)

    leaders = layer()
    layer('b')  # 天然资源
    layer('H')  # 资格
    layer('h')  # 肥力
    spots = layer()
    layer()  # 回退
    return leaders, spots, word(), layer('b'), word(), word(), layer()


def terrain(data, count):
    # probe 的完整模式先输出 20 个状态字，再依次输出 11 个单字节图层。
    def field(i):
        return data[80 + i * count:80 + (i + 1) * count]

    b, e, f, wet, nw = map(field, (4, 3, 5, 7, 10))
    terrain_ids = [(v - 2) * 3 + z if v >= 2 else 16 - v for v, z in zip(b, e)]
    features = [w or [-1, 34, {2: 31, 3: 32, 4: 0}.get(v, -1), 1, 5, 2, 3, 30, 4, 33][t]
                for v, t, w in zip(b, f, nw)]
    return dict(terrain=terrain_ids, feature=features, wet=list(wet))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path)
    parser.add_argument('database', type=Path)
    parser.add_argument('--build', type=Path, default=Path('build'))
    parser.add_argument('--count', type=int, default=24)
    parser.add_argument('--seed', type=int, default=20261216)
    args = parser.parse_args()
    if args.count <= 0:
        parser.error('样本数必须大于零')
    lua, civ = load_lua(args.game, args.database)

    def exe(name):
        return args.build.resolve() / (name + ('.exe' if os.name == 'nt' else ''))

    pool = subprocess.check_output([exe('seedlab'), 'list'], encoding='utf8').splitlines()
    leaders = [line.split()[0] for line in pool if line.startswith('LEADER_')]
    rng = random.Random(args.seed)
    failed = missing = 0
    for j in range(args.count):
        size = 3 + j % 3
        width, height = {3: (84, 54), 4: (96, 60), 5: (106, 66)}[size]
        config = [str(size), *(str(rng.randint(1, 3)) for _ in range(6)), str(j % 2)]
        ms, gs = (rng.randrange(-2**31, 2**31) for _ in range(2))
        leader = 'RANDOM' if j % 4 == 0 else rng.choice(leaders)
        case = f'{" ".join(config)}\n{ms} {gs} {leader} {2*size+1} {3*(size+1)}\n'
        result = read_start(subprocess.check_output([exe('starts_probe')], input=case.encode()))
        indices, spots, ocean, prepared, initial, expected_state, expected = result
        roster = [civ[leaders[i]] for i in indices]
        if ocean != 0xffffffff:
            roster.remove('CIVILIZATION_MAORI')
            expected = [v for v in expected if v != ocean]
        if len(spots) != len(roster) or len(expected) != len(roster):
            missing += 1
            print('陆地席位不足，跳过', case.strip())
            continue
        raw = subprocess.check_output([exe('probe'), *config], input=f'{ms}\n'.encode())
        rows = terrain(raw, width * height)
        state, seats = lua.globals().replay(width, lua.table_from(rows, recursive=True), lua.table_from(roster),
                                            lua.table_from(spots), lua.table_from(prepared), initial)
        actual = [seats[i+1] for i in range(len(roster))]
        if actual != expected or state != expected_state:
            failed += 1
            print('输入', case.strip(), 'Lua', actual, state, 'C++', expected, expected_state)
    print(f'XP2 陆地分席与随机状态共 {args.count} 组，差异 {failed} 组，跳过 {missing} 组')
    return int(bool(failed or missing))


if __name__ == '__main__':
    raise SystemExit(main())
