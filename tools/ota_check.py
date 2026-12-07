"""Before a release is published: the test node, running the release before, takes the new one over the air from the
real hub, as nodes in the field will, and must come back running it. What the release workflow cannot show without a
real node and a real hub: that the update reaches the node, that the node keeps it, and that it reaches the hub with it.

    py tools/ota_check.py COM9 192.168.1.236 NEW.bin PREVIOUS.bin --secrets C:\\path\\to\\secrets.h

NEW.bin and PREVIOUS.bin are signed node firmware for the classic ESP32, as releases publish them (the .bin without
-full). The test node must be paired with that hub already. It:

1. refuses to start while the hub already offers firmware for the classic ESP32, which is someone else's;
2. writes the previous release's program to the node, as tools/hw_check.py writes a build, keeping its pairing and
   hardware settings, restarts it, and waits until the hub lists it running that version;
3. puts the new release on the hub's Node firmware, restarts the node so it reports and hears an update is ready, and
   waits until the hub lists it running the new version, having fetched it, checked its signature, restarted into it
   and kept it;
4. takes the new release off the hub again, whatever happened, so the hub offers nothing it was not asked to.

Without a test node on USB, a paired node the hub can reach over the air can stand in for it, given by its address
and with - for the port:

    py tools/ota_check.py - 192.168.1.236 NEW.bin PREVIOUS.bin --node A4-F0-0F-66-71-C0 --secrets ...

It is not put back on the release before, as no cable reaches it: it must run an older version than the new one, and
have reported within the last REMOTE_HEARD seconds. The new release goes on the hub as before, with that node as its
pilot, so no other node is offered it until it has run it for a day; the check waits up to REMOTE_UPDATED_WITHIN for
the node's next report, its fetch and its restart, and takes the file off the hub again whatever happened. A node
running it then keeps it: it is how the node gets the release.

The hub's password is read as tools/hw_check.py reads it, and never printed. Exits 1 if anything is wrong.
.github/workflows/release.yml runs it on the PC beside the hub before it publishes a release.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hw_check import CHIP, HUB_CHIP, OTADATA, espnow, fail, password, restart_and_read  # noqa: E402
from hub_login import DigestLogin, send  # noqa: E402  (beside this file)

UPDATED_WITHIN = 300  # seconds: the node's report, then about a minute for 1 MB, a restart, and its first report
HEARD_WITHIN = 90
REMOTE_HEARD = 30 * 60  # seconds: a node far off reports every 10 min, or sooner when its sensor fires
REMOTE_UPDATED_WITHIN = 45 * 60  # its next report or two, and a slower fetch at the edge of its range
MARK = b'sensors2onvif-node-version='


def version_of(image):
    m = re.search(re.escape(MARK) + rb'([\x20-\x7e]{1,24})\0', image)
    if not m:
        fail('no version in the file: is it node firmware?')
    return m.group(1).decode()


def call(host, secret, method, url, body=None):
    headers = {}
    if isinstance(body, str):
        headers['Content-Type'] = 'application/x-www-form-urlencoded'
    login = _logins.setdefault((host, secret), DigestLogin('admin', secret))
    if body is not None and len(body) > 4096 and not login.ready():  # a firmware file is not sent only to be refused
        login.prime(host, 80, 120)
    status, _, data = send(host, 80, method, url, login, body, headers, timeout=120)
    return status, data


_logins = {}  # one login to the hub for the whole check: tools/hub_login.py


def offered(host, secret):
    return [f for f in espnow(host, secret).get('nodeFirmware', []) if f.get('name') == HUB_CHIP]


def node_runs(host, secret, version, since, within, node=None, every=5):
    """The hub's row for the node once it lists it running version, from a report since then; None if not in time.
    node, as A4-F0-0F-66-71-C0, for that node alone."""
    end = time.time() + within
    while time.time() < end:
        for n in espnow(host, secret)['nodes']:
            if node and n.get('node', '').upper() != node:
                continue
            if n.get('chip') == HUB_CHIP and n.get('version') == version and n.get('ago') is not None and n['ago'] <= time.time() - since + 2:
                return n
        time.sleep(every)
    return None


def take_off(host, secret, number, version):
    status = call(host, secret, 'POST', '/api/node-firmware/delete', f'chip={number}')[0]
    if status != 200 or offered(host, secret):
        fail(f"could not take {version} off the hub's Node firmware ({status}): remove it by hand")
    print('ok    and the hub offers it no more')


def over_network(args, secret, new, new_version):
    """A paired node far off, given by its address, takes the new release as the hub's pilot."""
    node = args.node.upper().replace(':', '-')
    rows = [n for n in espnow(args.hub, secret)['nodes'] if n.get('node', '').upper() == node]
    if not rows:
        fail(f'the hub has no node {node}')
    row = rows[0]
    if row.get('chip') != HUB_CHIP:
        fail(f"{node} is not a {HUB_CHIP} node: {row.get('chip')}")
    if row.get('version') == new_version:
        fail(f'{node} runs {new_version} already')
    if row.get('ago') is None or row['ago'] > REMOTE_HEARD:
        fail(f"{node} was not heard in the last {REMOTE_HEARD // 60} min (last {row.get('ago')} s ago)")
    print(f"ok    {node} runs {row.get('version')}, heard {row['ago']} s ago, at {row.get('rssi')} dBm")
    number = None
    try:
        status, said = call(args.hub, secret, 'PUT', '/api/node-firmware', new)
        if status != 200:
            fail(f'the hub refused {new_version}: {status} {said[:200]!r}')
        number = next((f['chip'] for f in offered(args.hub, secret)), None)
        status, said = call(args.hub, secret, 'POST', '/api/node-firmware/pilot', f'chip={number}&mac={node}')
        if status != 200:
            fail(f'the hub would not make {node} the pilot: {status} {said[:200]!r}')
        print(f'ok    the hub took {new_version} for {HUB_CHIP} nodes, {node} alone first')
        started = time.time()
        row = node_runs(args.hub, secret, new_version, started, REMOTE_UPDATED_WITHIN, node, every=30)
        if not row:
            rows = [n for n in espnow(args.hub, secret)['nodes'] if n.get('node', '').upper() == node]
            fail(f'{node} did not come back running {new_version} within {REMOTE_UPDATED_WITHIN // 60} min: '
                 + json.dumps([{k: n.get(k) for k in ('node', 'version', 'update', 'ago')} for n in rows]))
        print(f"ok    {node} fetched {new_version} over the air, kept it, and reached the hub with it, "
              f"{time.time() - started:.0f} s after the hub offered it, at {row.get('rssi')} dBm")
    finally:
        if number is not None:
            take_off(args.hub, secret, number, new_version)
    print('all good')


def main():
    parser = argparse.ArgumentParser(description='Update the test node over the air to a release, before it is published.')
    parser.add_argument('port')
    parser.add_argument('hub')
    parser.add_argument('new')
    parser.add_argument('previous')
    parser.add_argument('--secrets', help="the hub's include/secrets.h, for its password")
    parser.add_argument('--node', help='a paired node to update over the network instead, such as A4-F0-0F-66-71-C0; port -')
    args = parser.parse_args()
    secret = password(args.secrets)
    new, previous = open(args.new, 'rb').read(), open(args.previous, 'rb').read()
    new_version, previous_version = version_of(new), version_of(previous)
    if new_version == previous_version:
        fail(f'both files are {new_version}')
    if offered(args.hub, secret):
        fail(f"the hub already offers {HUB_CHIP} nodes firmware: remove it from the hub's Node firmware first")
    if args.node:
        return over_network(args, secret, new, new_version)

    # The previous release, as a node in the field runs it. Only the program: its pairing and settings stay.
    print(f'writing {previous_version}, the release before, to the node on {args.port}')
    program = os.path.join(os.path.dirname(os.path.abspath(args.previous)), 'previous-program.bin')
    open(program, 'wb').write(previous)  # the signature after the image is read by nothing at start-up
    for step in (['erase-region', OTADATA[0], OTADATA[1]], ['write-flash', '0x10000', program]):
        flash = subprocess.run([sys.executable, '-m', 'esptool', '--chip', CHIP, '--port', args.port, '--baud', '115200',
                                '--after', 'no-reset', *step],
                               capture_output=True, text=True, env=dict(os.environ, PYTHONIOENCODING='utf-8'))
        if flash.returncode != 0:
            fail(f'esptool could not {step[0]} the node:\n' + (flash.stdout + flash.stderr)[-1500:])
    started = time.time()
    restart_and_read(args.port, 40)
    if not node_runs(args.hub, secret, previous_version, started, HEARD_WITHIN):
        fail(f'the hub did not hear the node running {previous_version} within {HEARD_WITHIN} s')
    print(f'ok    the node runs {previous_version}, and the hub hears it')

    number = None
    try:
        status, said = call(args.hub, secret, 'PUT', '/api/node-firmware', new)
        if status != 200:
            fail(f'the hub refused {new_version}: {status} {said[:200]!r}')
        number = next((f['chip'] for f in offered(args.hub, secret)), None)
        print(f'ok    the hub took {new_version} for {HUB_CHIP} nodes')
        started = time.time()
        restart_and_read(args.port, 5)  # it reports at once, hears an update is ready, and fetches it
        row = node_runs(args.hub, secret, new_version, started, UPDATED_WITHIN)
        if not row:
            rows = [n for n in espnow(args.hub, secret)['nodes'] if n.get('chip') == HUB_CHIP]
            fail(f'the node did not come back running {new_version} within {UPDATED_WITHIN} s: '
                 + json.dumps([{k: n.get(k) for k in ('node', 'version', 'update', 'ago')} for n in rows]))
        print(f"ok    the node fetched {new_version} over the air, kept it, and reached the hub with it, "
              f"{time.time() - started:.0f} s after its restart, at {row.get('rssi')} dBm")
    finally:
        if number is not None:
            take_off(args.hub, secret, number, new_version)
    print('all good')


if __name__ == '__main__':
    main()
