"""PlatformIO pre-build script: names the firmware after the git commit it is built from, as the hub's does.

Writes include/version.h (not kept in git), only when the name changes, so an unchanged build stays fast. A tag such as
v1.2.0 gives "v1.2.0"; without one, the commit, such as "c336d03". A "+" at the end means the build had uncommitted changes:
short, as the hub takes a node's version of at most 24 characters.
The node tells the hub this name, which its ESP-NOW page shows. NODE_RELEASE is the number of the newest release tag
before the build, as the hub's (hub/tools/version.py): a node refuses an update signed with a lower one.
"""
import os
import re
import subprocess

Import('env')  # noqa: F821  (provided by PlatformIO)

root = env.subst('$PROJECT_DIR')  # noqa: F821
try:
    version = subprocess.run(['git', 'describe', '--tags', '--always', '--dirty=+'], cwd=root,
                             capture_output=True, text=True, check=True, timeout=20).stdout.strip() or 'unknown'
except (OSError, subprocess.SubprocessError):
    version = 'unknown'

try:  # the release this build comes from or follows: the newest release tag before it
    tag = subprocess.run(['git', 'describe', '--tags', '--abbrev=0', '--match', 'v[0-9]*'], cwd=root,
                         capture_output=True, text=True, timeout=20).stdout.strip()
except (OSError, subprocess.SubprocessError):
    tag = ''
m = re.match(r'v(\d+)\.(\d+)\.(\d+)', tag)
release = int(m.group(1)) * 1000000 + int(m.group(2)) * 1000 + int(m.group(3)) if m else 0

text = ('// Written by tools/version.py on every build; not kept in git.\n'
        '#pragma once\n'
        f'#define NODE_VERSION "{version}"\n'
        f'#define NODE_RELEASE {release}  // {tag or "no release tag"}; an update signed with a lower one is refused\n')
path = os.path.join(root, 'include', 'version.h')
try:
    with open(path, encoding='utf8') as f:
        same = f.read() == text
except OSError:
    same = False
if not same:
    with open(path, 'w', encoding='utf8', newline='\n') as f:
        f.write(text)
print('Node firmware version:', version)
