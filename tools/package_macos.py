"""从独立的 CMake 安装目录生成 Apple Silicon 压缩包，实测解压版后才替换输出文件。"""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile, ZIP_DEFLATED


ROOT = Path(__file__).resolve().parents[1]
NAME = 'Civ6SeedLab-macOS-arm64'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path, help='已编译 seedlab 的 Release 构建目录')
    parser.add_argument('--out', type=Path, default=ROOT / 'dist')
    args = parser.parse_args()
    if sys.platform != 'darwin':
        parser.error('请在 macOS 上打包并运行解压测试')
    args.out.mkdir(parents=True, exist_ok=True)
    target = args.out.resolve() / (NAME + '.zip')
    with TemporaryDirectory(prefix='seedlab-', dir=target.parent) as tmp:
        folder = Path(tmp) / NAME
        subprocess.run(['cmake', '--install', args.build, '--config', 'Release', '--prefix', folder], check=True)
        binary = folder / 'seedlab'
        if subprocess.check_output(['lipo', '-archs', binary], text=True).strip() != 'arm64':
            raise SystemExit('仅接受原生 arm64 版，请指定 -DCMAKE_OSX_ARCHITECTURES=arm64')
        for line in subprocess.check_output(['otool', '-L', binary], text=True).splitlines()[1:]:
            if not line.strip().startswith(('/usr/lib/', '/System/Library/')):
                raise SystemExit(f'发现非系统动态库：{line}')
        # 不压缩整个构建目录，也不带入本机任务库、开发探针、SSH 配置或访达元数据。
        archive = Path(tmp) / target.name
        with ZipFile(archive, 'w', compression=ZIP_DEFLATED, compresslevel=9) as output:
            for path in sorted(folder.iterdir()):
                if not path.is_file() or path.is_symlink():
                    raise SystemExit(f'安装目录含非预期项目：{path.name}')
                output.write(path, f'{NAME}/{path.name}')
        subprocess.run([sys.executable, '-B', ROOT / 'tests/macos_package.py', archive], check=True)
        archive.replace(target)
    print(f'{target}\nSHA-256: {hashlib.sha256(target.read_bytes()).hexdigest()}')


if __name__ == '__main__':
    main()
