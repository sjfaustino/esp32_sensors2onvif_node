"""Measures how much of the node's decisions (lib/nodeproto) the unit tests run, as CI does on each push.

  python tools/coverage.py

Builds into .pio/coverage, apart from the usual builds, with gcc's --coverage, and writes:
  .pio/coverage/report/index.html   each file, line by line
  .pio/coverage/summary.md          the totals per file, which CI shows with the run
Needs gcovr (pip install gcovr) and the gcov that comes with the g++ the PC build uses.
"""
import glob
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, '.pio', 'coverage')


def main():
    env = dict(os.environ, PLATFORMIO_BUILD_DIR=os.path.join(OUT, 'build'), PLATFORMIO_BUILD_FLAGS='--coverage -lgcov')  # -l goes to the link
    for old in glob.glob(os.path.join(OUT, '**', '*.gcda'), recursive=True):
        os.remove(old)
    failed = subprocess.run(['pio', 'test', '-e', 'native'], cwd=ROOT, env=env).returncode
    os.makedirs(os.path.join(OUT, 'report'), exist_ok=True)
    summary = os.path.join(OUT, 'summary.json')
    if subprocess.run([sys.executable, '-m', 'gcovr', '--root', '.', '--object-directory', os.path.join(OUT, 'build'),
                       '--filter', 'lib/nodeproto/', '--gcov-ignore-errors', 'no_working_dir_found',
                       '--merge-mode-functions', 'separate', '--html-details', os.path.join(OUT, 'report', 'index.html'),
                       '--json-summary', summary, '--txt-summary'], cwd=ROOT).returncode:
        return 1
    s = json.load(open(summary))
    lines = [f"### Coverage of the node's decisions: {s['line_percent']:.1f}% of lines, {s['branch_percent']:.1f}% of branches",
             '', 'Measured over the unit tests.', '', '| File | Lines | Branches |', '| --- | ---: | ---: |']
    for f in sorted(s['files'], key=lambda f: f['filename']):
        branches = f"{f['branch_percent']:.1f}% of {f['branch_total']}" if f['branch_total'] else 'none'
        lines.append(f"| `{f['filename']}` | {f['line_percent']:.1f}% of {f['line_total']} | {branches} |")
    with open(os.path.join(OUT, 'summary.md'), 'w', encoding='utf-8') as out:
        out.write('\n'.join(lines) + '\n')
    print(f"line coverage {s['line_percent']:.1f}%, branch coverage {s['branch_percent']:.1f}%")
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
