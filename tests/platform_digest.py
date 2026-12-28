"""用全部原生对照配置生成逐格摘要。这里比对编译平台，不调用游戏或加载私有存档。"""
from hashlib import sha256
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from native_validation import CELLS, SIZES, execute, probe_input


def snapshot(probe):
    result = sha256()
    seen, scripts, sizes = set(), set(), set()
    tiles = 0
    for path in sorted((ROOT / 'tests/native').glob('*.json'), key=lambda p: p.name):
        samples = sha256()
        for case in json.loads(path.read_bytes()):
            line = probe_input(case)
            if line in seen:
                continue
            seen.add(line)
            scripts.add(case['map'])
            sizes.add(case['size'])
            data = execute([probe], line)
            width, height = SIZES[case['size']]
            if ((data['width'], data['height']) != (width, height) or
                    any(len(data[k]) != width * height for k in CELLS)):
                raise ValueError(f'{path.name} 的 {case["seed"]} 输出图层不完整')
            tiles += width * height
            # 包含全部地块、补放资源、文明与城邦、随机终态；去掉行尾和 JSON 排版差异。
            samples.update(line.encode())
            samples.update(json.dumps(data, sort_keys=True, separators=(',', ':')).encode())
        print(f'{path.name}: {samples.hexdigest()}', file=sys.stderr)
        result.update(samples.digest())
    if not seen:
        raise ValueError('没有找到跨平台对照样本')
    print(f'{len(seen)} 组配置，{len(scripts)} 种地图，{len(sizes)} 档尺寸，{tiles} 个地块', file=sys.stderr)
    return result.hexdigest()


if __name__ == '__main__':
    print(snapshot(Path(sys.argv[1]).resolve()))
