#!/usr/bin/env python3
"""Compile myron Stage B-1 strictly read-only SM8850 UFS probe into build/sheng-ufs/libShengUfs.a."""
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path.cwd().resolve()
DEVICE = Path(os.environ.get('UNIXNU_DEVICE', Path(__file__).resolve().parents[1])).resolve()
sys.path.insert(0, str(ROOT / 'scripts'))
from kernel_target import TRIPLE, check_object  # noqa: E402


def main() -> None:
    source = DEVICE / 'package/MyronUfsProbe.cpp'
    if not source.is_file():
        raise SystemExit(f'Missing probe source: {source}')
    recipe = ROOT / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json'
    if not recipe.is_file():
        raise SystemExit(f'Missing XNU compile record: {recipe}')
    record = json.loads(recipe.read_text().strip().rstrip(','))

    out = ROOT / 'build/sheng-ufs'
    out.mkdir(parents=True, exist_ok=True)
    obj = out / 'MyronUfsProbe.o'

    args = record['arguments']
    cmd = []
    i = 0
    while i < len(args):
        val = args[i]
        if val == record['file']:
            cmd.append(str(source))
        elif val == '-o':
            cmd.extend(['-o', str(obj)])
            i += 1
        elif val == '-Xclang' and i + 1 < len(args) and args[i + 1].startswith('-W'):
            i += 1
        elif not val.startswith('-W'):
            cmd.append(val)
        i += 1

    cmd.extend([
        '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-parameter', '-Wno-c99-designator', '-Wno-reorder-init-list',
        '-Wno-deprecated-enum-enum-conversion', '-Wno-unnecessary-virtual-specifier',
        '-mgeneral-regs-only',
        '-I', str(DEVICE / 'package'),
        '-I', str(ROOT / '.cache/xnu-work/osfmk'),
    ])
    (out / 'compile-command.json').write_text(json.dumps(cmd, indent=2) + '\n')
    res = subprocess.run(cmd, cwd=record['directory'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    (out / 'compile.log').write_text(res.stdout)
    if res.returncode != 0:
        raise SystemExit(res.stdout[-4000:])
    check_object(obj.read_bytes(), 'NativeUfs')
    archive = out / 'libShengUfs.a'
    archive.unlink(missing_ok=True)
    subprocess.run(['xcrun', 'ar', 'rcs', str(archive), str(obj)], check=True)
    print(f'MyronUfsProbe: -Werror build and {TRIPLE} object audit passed -> {archive}')


if __name__ == '__main__':
    main()
