"""构建时冻结探针源码，避免运行时切换分支造成两端算法不一致。"""
import gzip
from hashlib import sha256
import json
from pathlib import Path
import sys

NAME = 'seedlab-worker.json.gz'


def bundle(probe, minimap, paths):
    sources = {}
    for name in paths:
        p = Path(name)
        if (p.is_absolute() or '..' in p.parts or p.parts[0] not in ('src', 'include', 'tools')
                or p.suffix not in ('.cpp', '.hpp')):
            raise ValueError(f'不允许分发的源码路径：{name}')
        sources[p.as_posix()] = p.read_text('utf8')
    units = [name for name in sources if name.endswith('.cpp')]
    engine = sha256(json.dumps(sources, sort_keys=True).encode()).hexdigest()
    data = dict(engine=engine, sources=sources, units=units,
                local={p.name: sha256(p.read_bytes()).hexdigest() for p in (probe, minimap)})
    output = probe.with_name(NAME)
    body = gzip.compress(json.dumps(data, ensure_ascii=False).encode(), mtime=0)
    if not output.exists() or output.read_bytes() != body:
        temp = output.with_suffix('.tmp')
        temp.write_bytes(body)
        temp.replace(output)


def load(probe):
    path = probe.with_name(NAME)
    if not path.is_file():
        raise ValueError('缺少 Mac 计算包，请开启 SEEDLAB_DISTRIBUTED 后构建 seedlab_distributed')
    data = json.loads(gzip.decompress(path.read_bytes()))
    for p in (probe, probe.with_name('discovery_map' + probe.suffix)):
        if sha256(p.read_bytes()).hexdigest() != data['local'][p.name]:
            raise ValueError('探针或小地图与计算包不同步，请重新构建 seedlab_distributed')
    del data['local']
    return data


if __name__ == '__main__':
    bundle(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3:])
