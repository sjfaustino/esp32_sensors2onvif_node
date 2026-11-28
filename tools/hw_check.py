"""Flashes a real node beside a real hub with this checkout's build, and checks the hub hears it: what the PC tests
cannot show, such as the radio, the board's own pins and sleep.

    python tools/hw_check.py COM9 192.168.1.236 --secrets C:\\path\\to\\secrets.h

The node must be paired with that hub already. Only the program is written, at 0x10000, and the record of which slot
to start erased, so the node keeps its pairing and its hardware settings, as an update from the hub would. Then it is restarted, as its reset button would, and must:
start this build, still paired; and reach the hub, which must list it with this build's version and a report from
since the restart. The build is .pio/build/esp32dev/firmware.bin (pio run -e esp32dev first): the test node is a
classic ESP32.

The hub's password is read from HUB_PASSWORD, or else the hub's secrets.h given (WEB_PASSWORD, or SETUP_AP_PASSWORD),
and never printed. Exits 1 if anything is wrong. .github/workflows/node.yml runs it on the PC beside the hub.
"""
import argparse
import base64
import http.client
import json
import os
import re
import subprocess
import sys
import time

import serial

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ENV, CHIP, HUB_CHIP = 'esp32dev', 'esp32', 'ESP32'  # PlatformIO's environment, esptool's chip, the hub's name for it
HEARD_WITHIN = 90  # seconds after the restart for the hub to list the report
OTADATA = ('0xe000', '0x2000')  # which program slot the chip starts, in the partition table every node build uses


def fail(text):
    sys.exit('FAIL  ' + text)


def password(secrets):
    if os.environ.get('HUB_PASSWORD'):
        return os.environ['HUB_PASSWORD']
    try:
        text = open(secrets, encoding='utf-8').read()
    except (OSError, TypeError):
        fail('no HUB_PASSWORD, and no secrets.h to read it from (--secrets)')
    for name in ('WEB_PASSWORD', 'SETUP_AP_PASSWORD'):
        m = re.search(r'^\s*#define\s+' + name + r'\s+"([^"]*)"', text, re.M)
        if m and m.group(1):
            return m.group(1)
    fail('no password in HUB_PASSWORD or ' + secrets)


def espnow(host, secret):
    c = http.client.HTTPConnection(host, 80, timeout=15)
    c.request('GET', '/api/espnow', headers={'Authorization': 'Basic ' + base64.b64encode(f'admin:{secret}'.encode()).decode()})
    r = c.getresponse()
    data = r.read()
    c.close()
    if r.status == 401:
        fail('the hub refused the password')
    if r.status != 200:
        fail(f'the hub answered {r.status} for /api/espnow')
    return json.loads(data)


def built_version():
    text = open(os.path.join(ROOT, 'include', 'version.h'), encoding='utf-8').read()
    return re.search(r'#define\s+NODE_VERSION\s+"([^"]*)"', text).group(1)


def restart_and_read(port, seconds):
    """Restarts the node with a short pulse on RTS, its EN line, with DTR low so it starts its firmware and not its
    bootloader, and returns what it prints until it goes to sleep, or for seconds."""
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 0.5
    s.dtr = s.rts = False
    s.open()
    s.rts = True
    time.sleep(0.12)
    s.rts = False
    got, end = b'', time.time() + seconds
    while time.time() < end and b'Sleeping' not in got:
        got += s.read(4096)
    got += s.read(4096)
    s.close()
    return got.decode('utf-8', errors='replace')


def main():
    parser = argparse.ArgumentParser(description='Flash the test node with this build and check the hub hears it.')
    parser.add_argument('port')
    parser.add_argument('hub')
    parser.add_argument('--secrets', help="the hub's include/secrets.h, for its password")
    args = parser.parse_args()
    secret = password(args.secrets)
    version = built_version()
    image = os.path.join(ROOT, '.pio', 'build', ENV, 'firmware.bin')
    if not os.path.exists(image):
        fail(f'no {image}: pio run -e {ENV} first')

    # A node fetches a firmware the hub offers for its chip, and would leave this build for it during the test.
    before = espnow(args.hub, secret)
    offered = [f for f in before.get('nodeFirmware', []) if f.get('name') == HUB_CHIP]
    if offered:
        fail(f"the hub offers {HUB_CHIP} nodes firmware {offered[0].get('version')}, which the node would take in place "
             "of this build: remove it from the hub's Node firmware first")

    # The program goes in the first slot, app0. After an update over the air the chip starts the second, app1, as the
    # otadata partition says: so that is erased too, and with none the chip starts app0. The pairing and the hardware
    # settings are in nvs, which is left alone.
    print(f'flashing {version} to the node on {args.port}')
    for step in (['erase-region', OTADATA[0], OTADATA[1]], ['write-flash', '0x10000', image]):
        flash = subprocess.run([sys.executable, '-m', 'esptool', '--chip', CHIP, '--port', args.port, '--baud', '115200',
                                '--after', 'no-reset', *step],
                               capture_output=True, text=True, env=dict(os.environ, PYTHONIOENCODING='utf-8'))
        if flash.returncode != 0:
            fail(f'esptool could not {step[0]} the node:\n' + (flash.stdout + flash.stderr)[-1500:])

    started = time.time()
    said = restart_and_read(args.port, 40)
    print('\n'.join('  node: ' + line.strip() for line in said.splitlines()
                    if line.strip() and not line.startswith(('ets ', 'rst:', 'configsip', 'clk_drv', 'mode:', 'load:', 'entry ', 'ho 0'))))
    banner = re.search(r'sensors2onvif node (\S+), fingerprint (\S+)', said)
    if not banner:
        fail('the node did not start: no banner within 40 s')
    if banner.group(1) != version:
        fail(f'the node started {banner.group(1)}, not this build, {version}')
    if 'Not paired' in said or 'pairing again' in said:
        fail('the node is not paired with the hub: pair it once by hand, then run this again')
    if 'Sleeping' not in said:
        fail('the node did not go to sleep within 40 s')
    print(f'ok    the node runs {version}, paired, and went to sleep')

    node = None
    while time.time() < started + HEARD_WITHIN:
        rows = [n for n in espnow(args.hub, secret)['nodes'] if n.get('chip') == HUB_CHIP and n.get('version') == version]
        heard = [n for n in rows if n.get('ago') is not None and n['ago'] <= time.time() - started + 2]
        if heard:
            node = heard[0]
            break
        time.sleep(5)
    if not node:
        fail(f'the hub did not list a report from the node with {version} within {HEARD_WITHIN} s of its restart')
    print(f"ok    the hub heard {node['node']} running {version}, {node['ago']} s ago, at {node.get('rssi')} dBm")
    print('all good')


if __name__ == '__main__':
    main()
