"""只读盘点本机 XP2 地图依赖。输出文件标识和行号，不导出游戏代码或数据库记录。"""
import argparse
import hashlib
import json
import re
import sqlite3
import xml.etree.ElementTree as xml
from pathlib import Path


# 入口来自对应 DLC，公共依赖始终以风云变幻覆盖基础版。只接受已登记的脚本。
MAP_SCRIPTS = {
    'lakes': ('Expansion2', 'Lakes.lua'),
    'pangaea': ('Expansion2', 'Pangaea.lua'),
    'highlands': ('Byzantium_Gaul', 'Highlands_XP2.lua'),
    'wetlands': ('Portugal', 'Wetlands_XP2.lua'),
    'sevenseas': ('Expansion2', 'Seven_Seas.lua'),
    'continents': ('Expansion2', 'Continents.lua'),
    'continentsislands': ('Expansion2', 'Continents_Islands.lua'),
    'smallcontinents': ('Expansion2', 'Small_Continents.lua'),
    'fractal': ('Expansion2', 'Fractal.lua'),
    'primordial': ('Expansion2', 'Primordial.lua'),
    'inlandsea': ('Expansion2', 'InlandSea.lua'),
    'islandplates': ('Expansion2', 'Island_Plates.lua'),
    'splinteredfractal': ('Expansion2', 'Splintered_Fractal.lua'),
    'terra': ('Expansion2', 'Terra.lua'),
    'tiltedaxis': ('Expansion2', 'Tilted_Axis.lua'),
    'shuffle': ('Expansion2', 'Shuffle.lua'),
    'archipelago': ('Expansion1', 'Archipelago_XP2.lua'),
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def lua_index(source):
    # 只索引静态名称。保留换行，避免多行注释使后续定位错位。
    source = re.sub(r'--\[(=*)\[.*?\]\1\]', lambda m: '\n' * m[0].count('\n'), source, flags=re.S)
    info = {'lines': len(source.splitlines()), 'includes': [], 'functions': {}, 'api': {}, 'rules': []}
    for line_no, line in enumerate(source.splitlines(), 1):
        line = line.partition('--')[0]
        match = re.match(r'''\s*include\s*\(?\s*["']([^"']+)''', line)
        if match:
            info['includes'].append(Path(match[1]).stem)
        match = re.match(r'\s*(?:local\s+)?function\s+([\w:.]+)\s*\(', line)
        if match:
            info['functions'].setdefault(match[1], []).append(line_no)
        for api in re.findall(r'\b((?:Map|TerrainBuilder|StartPositioner|ResourceBuilder|AreaBuilder|'
                              r'Areas|Fractal|PlayerManager|MapConfiguration|GameConfiguration)\.\w+)\s*\(', line):
            info['api'].setdefault(api, []).append(line_no)
        info['rules'].extend(re.findall(r'\b(?:GameInfo|GlobalParameters)\.\w+', line))
    info['rules'] = sorted(set(info['rules']))
    return info


def rules_snapshot(db_file):
    tables = ['Maps', 'GlobalParameters', 'Terrains', 'Terrain_YieldChanges', 'Features',
              'Feature_YieldChanges', 'Feature_AdjacentYields', 'Feature_ValidTerrains',
              'Resources', 'Resource_YieldChanges', 'Resource_ValidTerrains', 'Resource_ValidFeatures',
              'StartBiasFeatures', 'StartBiasResources', 'StartBiasRivers', 'StartBiasTerrains',
              'CivilizationLeaders', 'Leaders_XP2', 'TypeTags', 'Eras', 'Improvements',
              'RandomEvents', 'Resource_Distribution', 'Resource_SeaLuxuries', 'Resource_SeaStrategics']
    db = sqlite3.connect(db_file.resolve().as_uri() + '?mode=ro', uri=True)
    try:
        snapshot = {}
        for name in tables:
            rows = list(db.execute(f'SELECT rowid, * FROM "{name}" ORDER BY rowid'))
            snapshot[name] = {'rows': len(rows), 'sha256': digest(json.dumps(rows).encode())}
        return snapshot
    finally:
        db.close()


def inventory(root, database=None, script="lakes"):
    xp = root / 'DLC/Expansion2'
    manifest = xp / 'Expansion2.modinfo'
    imported = {item.text.replace('\\', '/').lower() for tag in xml.parse(manifest).iter('ImportFiles')
                for item in tag.iter('File') if item.text}
    pack, filename = MAP_SCRIPTS[script]
    folder = root / 'DLC' / pack
    entry = folder / 'Maps' / filename
    data = {'lua': {}, 'dll': {}, 'manifest_sha256': digest(manifest.read_bytes())}
    entries = imported
    if folder != xp:
        source = folder / f'{pack}.modinfo'
        entries = {item.text.replace('\\', '/').lower() for tag in xml.parse(source).iter('ImportFiles')
                   if tag.get('criteria', '').endswith('_Expansion2') for item in tag.iter('File') if item.text}
        data['entry_manifest_sha256'] = digest(source.read_bytes())
    if f'maps/{filename.lower()}' not in entries or not entry.is_file():
        raise ValueError(f'未找到 {pack} 的 XP2 入口 Maps/{filename}，请核对安装版本')
    candidates = {}
    for file in sorted(root.rglob('*')):
        ext = file.suffix.lower()
        if ext not in ('.lua', '.dll') or not file.is_file():
            continue
        name = file.relative_to(root).as_posix()
        raw = file.read_bytes()
        info = {'sha256': digest(raw), 'bytes': len(raw)}
        if ext == '.dll':
            data['dll'][name] = info
            continue
        info.update(lua_index(raw.decode('utf-8-sig', errors='replace')))
        data['lua'][name] = info
        # 同名优先采用 XP2 明确导入的脚本，其余使用基础版。不含工坊覆盖。
        if file.is_relative_to(xp / 'Maps') and file.relative_to(xp).as_posix().lower() in imported:
            candidates[file.stem.lower()] = name
        elif file.parent == root / 'Base/Assets/Maps/Utility':
            candidates.setdefault(file.stem.lower(), name)
    seen = set()
    order = []

    def visit(key):
        if key.lower() not in candidates:
            raise ValueError(f'无法解析 {script} 静态依赖 {key}，请检查脚本版本')
        path = candidates[key.lower()]
        if path in seen:
            return
        seen.add(path)
        for dep in data['lua'][path]['includes']:
            visit(dep)
        order.append(path)

    candidates[entry.stem.lower()] = entry.relative_to(root).as_posix()
    visit(entry.stem)
    data[script] = order
    if database:
        data['gameplay'] = rules_snapshot(database)
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path, help='游戏安装根目录')
    parser.add_argument('--map', choices=tuple(MAP_SCRIPTS), default='lakes', help='要追踪的 XP2 地图入口')
    parser.add_argument('--db', type=Path, help='本局 DebugGameplay.sqlite')
    parser.add_argument('--out', type=Path, required=True, help='另存 JSON 索引')
    args = parser.parse_args()
    output = args.out.resolve()
    if output.suffix.lower() != '.json' or output.is_relative_to(args.root.resolve()):
        parser.error('索引请另存为安装目录外的 .json 文件')
    script = args.map
    data = inventory(args.root.resolve(), args.db, script)
    output.parent.mkdir(exist_ok=True, parents=True)
    output.write_text(json.dumps(data, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    scripts = [data['lua'][p] for p in data[script]]
    print(f"Lua {len(data['lua'])}，DLL {len(data['dll'])}，{script} {len(scripts)} 份脚本，"
          f"{sum(s['lines'] for s in scripts)} 行，"
          f"{len({k for s in scripts for k in s['api']})} 种静态接口")
    for path, info in zip(data[script], scripts):
        print(f"{info['sha256'][:12]}  {info['lines']:4}  {path}")


if __name__ == '__main__':
    main()
