"""由 Windows 经 SSH 送至 Mac。只缓存引擎可执行文件，编译和运行目录互相隔离。"""
import gzip
import hashlib
import json
import os
from pathlib import Path
import runpy
import subprocess
import sys
from tempfile import TemporaryDirectory


def main():
    n = int(sys.stdin.buffer.readline())
    data = json.loads(gzip.decompress(sys.stdin.buffer.read(n)))
    sources = data['sources']
    engine = hashlib.sha256(json.dumps(sources, sort_keys=True).encode()).hexdigest()
    units = [name for name in sources if name.endswith('.cpp')]
    if engine != data['engine'] or units != data['units']:
        raise SystemExit('计算包校验失败')
    folder = Path.home() / 'Civ6SeedLab-CPP-Bridge' / ('distributed-' + engine[:16])
    folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    probe = folder / ('discovery_probe.exe' if os.name == 'nt' else 'discovery_probe')
    with TemporaryDirectory(dir=folder) as directory:
        tmp = Path(directory)
        if not probe.is_file():
            for name, text in sources.items():
                path = Path(name)
                if (path.is_absolute() or '..' in path.parts or path.parts[0] not in ('src', 'include', 'tools')
                        or path.suffix not in ('.hpp', '.cpp')):
                    raise SystemExit('无效的源码路径')
                (tmp/path).parent.mkdir(parents=True, exist_ok=True)
                (tmp/path).write_text(text, encoding='utf8')
            print('正在编译 Mac 计算引擎…', flush=True)
            subprocess.run(['clang++', '-std=c++20', '-O3', '-DNDEBUG', '-ffp-contract=off', '-pthread',
                            '-Isrc', '-Iinclude', *units, '-o', 'probe.new'], cwd=tmp, check=True)
            os.replace(tmp/'probe.new', probe)
        for name in ('discovery_metrics.py','discovery_store.py','discovery_results.py'):
            (tmp/name).write_text(data['libraries'][name], encoding='utf8')
        sys.path.insert(0,str(tmp))
        (tmp/'worker.py').write_text(data['worker'], encoding='utf8')
        runpy.run_path(str(tmp/'worker.py'))['main'](probe)


if __name__ == '__main__':
    main()
