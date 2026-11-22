"""Runs clang-tidy, with the checks in .clang-tidy, over the node's own code that the PC build compiles: lib/nodeproto
and src/sim_main.cpp. The hub's library, in hub/, has its own run in the hub's project; the board's own src/ files
build only for the ESP32.

  pio run -e sim -t compiledb       # first: writes compile_commands.json
  python tools/tidy.py [clang-tidy]  # the clang-tidy program; by default the one on PATH, or LLVM's on Windows

Exits non-zero on any finding.
"""
import json
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def tidy_program():
    if len(sys.argv) > 1:
        return sys.argv[1]
    found = shutil.which('clang-tidy')
    if found:
        return found
    llvm = os.path.join(os.environ.get('ProgramFiles', ''), 'LLVM', 'bin', 'clang-tidy.exe')
    if os.path.exists(llvm):
        return llvm
    sys.exit('No clang-tidy: pip install clang-tidy, or install LLVM')


def main():
    os.chdir(ROOT)
    tidy = tidy_program()
    entries = json.load(open('compile_commands.json'))
    files = sorted({os.path.normpath(os.path.join(e.get('directory', ''), e['file'])) for e in entries})
    mine = [os.path.normpath(os.path.join(ROOT, p)) for p in ('lib/nodeproto', 'src')]
    files = [f for f in files if any(f.startswith(m + os.sep) for m in mine) and f.endswith('.cpp')]
    extra = ['--extra-arg=--target=x86_64-w64-mingw32'] if os.name == 'nt' else []  # MinGW's headers, as the PC build's g++ has

    def run(f):
        r = subprocess.run([tidy, '-p', '.', '--quiet', *extra, f], capture_output=True, text=True)
        return f, r.returncode, r.stdout + r.stderr

    failed = 0
    with ThreadPoolExecutor(os.cpu_count() or 4) as pool:
        for f, code, out in pool.map(run, files):
            lines = [line for line in out.splitlines() if 'warnings generated' not in line and 'warning generated' not in line
                     and 'Suppressed' not in line and 'Use -header-filter' not in line and line.strip()]
            if code or lines:
                failed += 1
                print('\n'.join(lines))
    print(f'clang-tidy: {len(files)} files, {failed} with findings')
    return 1 if failed or not files else 0


if __name__ == '__main__':
    sys.exit(main())
