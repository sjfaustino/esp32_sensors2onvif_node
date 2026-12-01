"""Checks this node against the releases before, of itself and of the hub, as nodes and hubs in the field mix them:

    python tools/versions_check.py      # builds what it needs under .pio/versions, then runs the three checks
    python tools/versions_check.py --node-release v0.5.0 --hub-release v0.9.0   # against releases of your choice
    python tools/versions_check.py --node-release v0.5.0 --hub-here-only        # as the hub's CI runs it

  1. the node's release before against the hub here (the hub submodule's), with that release's own tools/hub_check.py:
     a node not yet updated, beside a hub that was;
  2. this node against the hub's release before the one here, with this tools/hub_check.py: a node updated first;
  3. a node that goes back, with its pairing, from this firmware to its release before, as when its update is undone:
     it said what the newer one takes, the second byte of flags and Long Range, and the hub must hear it again within
     the sends a wake makes, answered in a way the older firmware opens and hears.

Each pairing found a fault the other tests could not: the third, two in the hub's 0.10.0, whose fixes came in 0.10.1. A
hub answer sent in Long Range is taken as not heard by firmware from before the node's 0.6.0, which cannot hear it; a
hub build without the PC build's last-mode command cannot say which mode it answered in: the Long Range part of the
third check is then skipped, and says so, rather than passed unseen.
"""
import json, os, re, shutil, subprocess, sys, tempfile, time
from hub_login import DigestLogin, send  # noqa: E402  (beside this file)

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HUB = os.path.join(HERE, 'hub')
BUILDS = os.path.join(HERE, '.pio', 'versions')
EXE = 'program.exe' if os.name == 'nt' else 'program'
SEND_TRIES = 5  # src/main.cpp: the sends of a report on one channel, before the node looks for the hub on the others
PASSWORD, WEB = 'test-pass', 18080  # as tools/hub_check.py
MAC, FOLDER = '020000000055', '02-00-00-00-00-55'  # the MAC src/sim_main.cpp starts with
failures = []


def api(method, path, body=None):
    """With the hub's own login, as its pages log in: Digest, or Basic from a hub from before Digest. A login of its own
    for each request, as the hub here may be another release from one request to the next."""
    status, _, data = send('127.0.0.1', WEB, method, path, DigestLogin('admin', PASSWORD), body, timeout=10)
    return status, data


def node_row():
    return next((n for n in json.loads(api('GET', '/api/espnow')[1])['nodes'] if n['node'] == FOLDER), {})


def check(name, ok, detail=''):
    print(('PASS ' if ok else 'FAIL ') + name + (f'  [{detail}]' if not ok and detail != '' else ''), flush=True)
    if not ok:
        failures.append(name)


def git(repo, *args):
    return subprocess.run(['git', '-C', repo, *args], capture_output=True, text=True).stdout.strip()


def release_before(repo):
    """The newest release tag that is in HEAD's history but not HEAD itself."""
    head = git(repo, 'rev-parse', 'HEAD')
    for tag in git(repo, 'tag', '--list', 'v*', '--sort=-v:refname').split():
        commit = git(repo, 'rev-list', '-n', '1', tag)
        if commit != head and subprocess.run(['git', '-C', repo, 'merge-base', '--is-ancestor', commit, head]).returncode == 0:
            return tag
    sys.exit(f'no release before HEAD in {repo}: fetch its tags')


def built(repo, tag, env, submodules):
    """The tag's PC build, in a worktree of its own, built once."""
    path = os.path.join(BUILDS, f'{os.path.basename(repo)}-{tag}')
    exe = os.path.join(path, '.pio', 'build', env, EXE)
    if not os.path.exists(exe):
        if not os.path.exists(path):
            subprocess.run(['git', '-C', repo, 'worktree', 'add', '--detach', '--force', path, tag], check=True, capture_output=True)
            if submodules:
                subprocess.run(['git', '-C', path, 'submodule', 'update', '--init'], check=True, capture_output=True)
        print(f'-- building {os.path.basename(repo)} {tag} ({env})', flush=True)
        if subprocess.run(['pio', 'run', '-e', env, '-d', path], capture_output=True).returncode:
            sys.exit(f'{os.path.basename(repo)} {tag} did not build: pio run -e {env} -d {path}')
    return path


def prune(in_use):
    """Removes the worktrees of releases no longer checked against: all but those in use and each project's two newest."""
    import shutil
    if not os.path.isdir(BUILDS):
        return
    keep = set(in_use)
    for repo, prefix in ((HERE, os.path.basename(HERE)), (HUB, 'hub')):
        keep.update(f'{prefix}-{t}' for t in git(repo, 'tag', '--list', 'v*', '--sort=-v:refname').split()[:2])
    for name in sorted(os.listdir(BUILDS)):
        if name in keep:
            continue
        repo = HUB if name.startswith('hub-') else HERE
        subprocess.run(['git', '-C', repo, 'worktree', 'remove', '--force', os.path.join(BUILDS, name)], capture_output=True)
        shutil.rmtree(os.path.join(BUILDS, name), ignore_errors=True)
        print(f'-- removed the worktree of {name}, no longer checked against', flush=True)
    for repo in (HERE, HUB):
        subprocess.run(['git', '-C', repo, 'worktree', 'prune'], capture_output=True)


def login_now(script):
    """A release's own tools/hub_check.py, with only its login brought up to date: its api(), which logged in with
    Basic, logs in as this branch's does, Digest to a hub that offers it, as the hub's web port now takes nothing else.
    What it checks of the node and the hub is the release's. Written beside it, as it finds its node's build from where
    it is."""
    text = open(script, encoding='utf-8').read()
    m = re.search(r'^def api\(method, path, body=None\):\n(?:    .*\n)+', text, re.M)
    if not m or 'Basic' not in m.group(0):
        return script  # it logs in as this one does already
    here = os.path.dirname(script)
    shutil.copy(os.path.join(HERE, 'tools', 'hub_login.py'), os.path.join(here, 'hub_login.py'))
    api = ("def api(method, path, body=None):\n"
           "    from hub_login import DigestLogin, send\n"
           "    status, _, data = send('127.0.0.1', WEB, method, path, DigestLogin('admin', PASSWORD), body, timeout=10)\n"
           "    return status, data\n")
    out = os.path.join(here, 'hub_check_login_now.py')
    with open(out, 'w', encoding='utf-8') as f:
        f.write(text[:m.start()] + api + text[m.end():])
    return out


def run_check(title, script, hub_dir):
    print(f'\n== {title}', flush=True)
    code = subprocess.run([sys.executable, script, hub_dir]).returncode
    check(title, code == 0)


class Program:
    def __init__(self, args):
        self.p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def ask(self, line, expect_start=None):
        self.p.stdin.write(line + '\n')
        self.p.stdin.flush()
        while True:
            out = self.p.stdout.readline()
            if not out:
                sys.exit(f'the program stopped at {line!r}')
            out = out.strip()
            if expect_start is None or out.startswith(expect_start) or out.startswith('unknown'):
                return out

    def stop(self):
        self.p.kill()
        self.p.wait()


def going_back(new_sim, old_sim, old_tag):
    print(f'\n== a node going back from this firmware to {old_tag}, as when its update is undone', flush=True)
    hub_exe = os.path.join(HUB, '.pio', 'build', 'host', EXE)
    unseen = []  # answers whose mode this hub build could not say
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as storage:
        hub = Program([hub_exe, '8000', storage, PASSWORD])
        node = Program([new_sim])
        try:
            if hub.p.stdout.readline().strip() != 'ready':
                sys.exit('the hub did not start')

            def sent_now():
                return hub.ask('last-sent', 'done last-sent')[len('done last-sent:'):].strip()

            def radio(data_hex):
                """The message reaches the hub; its answer, once sent, as (HEX, mode), or ('', '')."""
                sent_now()
                hub.ask(f'radio-raw {MAC} {data_hex}', 'done radio-raw')
                answer = sent_now()
                for _ in range(50):  # a confirmation goes once the report is saved, on the hub's next pass
                    if answer:
                        break
                    time.sleep(0.05)
                    answer = sent_now()
                mode = hub.ask('last-mode', 'done last-mode')
                if not mode.startswith('done'):  # a hub build from before the command: what it sent in is not known
                    unseen.append(True)
                    return (answer.split()[-1], 'usual') if answer else ('', '')
                mode = mode[len('done last-mode:'):].strip()
                return (answer.split()[-1], mode) if answer else ('', '')

            node.ask('seal 1', 'ok')  # below the 1000 every build starts at, so the one taking over uses new numbers
            api('POST', '/api/pairing/open', 'x=1')
            hello = node.ask('hello 1').split()[1]
            radio(hello)
            shown = json.loads(api('GET', '/api/pairing')[1])['waiting'][0]['fingerprint']
            api('POST', '/api/pairing/approve', f'mac={FOLDER}&fingerprint={shown}')
            node.ask('answer ' + radio(hello)[0])
            api('POST', f'/api/node-settings?path={FOLDER}', 'longRange=2')  # it may choose Long Range

            def confirmed(sim, counter, fresh, hears_long_range):
                """Sends the report as a node's wake does, up to SEND_TRIES times; the confirmation it took, or None."""
                hub.ask('end-alerts', 'done end-alerts')
                report = sim.ask(f'report 1 1 {counter} 0 {fresh}').split()[1]
                for tries in range(1, SEND_TRIES + 1):
                    answer, mode = radio(report)
                    if not answer or (mode == 'lr' and not hears_long_range):
                        continue
                    got = sim.ask(f'confirm 1 1 {counter} {answer}').split()
                    if got[0] == 'ok':
                        return got, tries
                return None, SEND_TRIES

            got, _ = confirmed(node, 1, 0, True)
            fresh = int(got[7]) if got else 0
            radio(node.ask(f'info 7200 0 RCWL-0516 new {fresh} extras lr').split()[1])
            row = node_row()
            check('the newer firmware says it takes more and sends in Long Range',
                  row.get('takesMore') is True and row.get('inLongRange') is True, row)
            got, _ = confirmed(node, 2, fresh, True)
            fresh = int(got[7]) if got else fresh
            node.stop()

            node = Program([old_sim])  # its update undone: the same node, its pairing kept, on the firmware before
            answered = node.ask('answer ' + radio(node.ask('hello 1').split()[1])[0])
            check(f'{old_tag} takes up the pairing', answered.startswith('paired'), answered)
            got, sends = confirmed(node, 3, 0, False)  # its last number from the hub went with the restart
            check(f'the hub confirms {old_tag} within the {SEND_TRIES} sends of a wake', got is not None, sends)
            fresh = int(got[7]) if got else 0
            radio(node.ask(f'info 7200 0 RCWL-0516 old {fresh}').split()[1])
            row = node_row()
            check('its info then tells the hub it takes neither', row.get('version') == 'old' and row.get('takesMore') is False
                  and row.get('inLongRange') is False, row)
            got, sends = confirmed(node, 4, fresh, False)
            check('and its next report is confirmed at its first send', got is not None and sends == 1, sends)
            if unseen:
                print('SKIP whether the answers went in a mode the older firmware hears: this hub build cannot say which mode '
                      'it answered in (its PC build has no last-mode command), so only their form was checked')
        finally:
            hub.stop()
            node.stop()


def main():
    import argparse
    p = argparse.ArgumentParser(description='Check this node against the releases before, of itself and of the hub.')
    p.add_argument('--node-release', help="the node's release to check against, instead of the one before HEAD")
    p.add_argument('--hub-release', help="the hub's release to check against, instead of the one before the hub here")
    p.add_argument('--hub-here-only', action='store_true',
                   help="only the checks of the hub here, as the hub's CI runs them for its own commit: not this node against an older hub")
    args = p.parse_args()
    node_tag = args.node_release or release_before(HERE)
    hub_tag = None if args.hub_here_only else args.hub_release or release_before(HUB)
    print(f'this node against its {node_tag}' + (f', and the hub here against its {hub_tag}' if hub_tag else ', with the hub here'), flush=True)
    for exe, how in ((os.path.join(HERE, '.pio', 'build', 'sim', EXE), 'pio run -e sim'),
                     (os.path.join(HUB, '.pio', 'build', 'host', EXE), 'pio run -e host -d hub')):
        if not os.path.exists(exe):
            sys.exit(f'missing {exe}: {how}')
    old_node = built(HERE, node_tag, 'sim', True)
    old_hub = None if args.hub_here_only else built(HUB, hub_tag, 'host', False)
    prune({os.path.basename(old_node)} | ({os.path.basename(old_hub)} if old_hub else set()))
    run_check(f'node {node_tag} against the hub here', login_now(os.path.join(old_node, 'tools', 'hub_check.py')), HUB)
    if old_hub:
        run_check(f'this node against hub {hub_tag}', os.path.join(HERE, 'tools', 'hub_check.py'), old_hub)
    going_back(os.path.join(HERE, '.pio', 'build', 'sim', EXE), os.path.join(old_node, '.pio', 'build', 'sim', EXE), node_tag)
    print(f'\n{len(failures)} failure(s): ' + '; '.join(failures) if failures else '\nall passed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
