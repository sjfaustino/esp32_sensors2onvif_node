"""Checks that this node's message code and the hub's understand each other: the node's PC build (env sim) against the
hub's PC build (env host in the hub's project), with this script carrying the messages between them as the radio would.

    pio run -e sim                                  # here
    pio run -e host -d hub                          # the hub, its submodule here
    python tools/hub_check.py [path to the hub's project]

It pairs the node, sends a sealed alert, checks the hub's confirmation and what comes with it, the way a node on the
board does, sends its info, and fetches this project's own C6 firmware through the hub, as an update would. Build the
esp32c6 environment first for that last part; without it, that part is skipped."""
import json, os, subprocess, sys, tempfile, time
from hub_login import DigestLogin, send  # noqa: E402  (beside this file)

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HUB_DIR = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, 'hub')
HUB_EXE = os.path.join(HUB_DIR, '.pio', 'build', 'host', 'program.exe' if os.name == 'nt' else 'program')
SIM_EXE = os.path.join(HERE, '.pio', 'build', 'sim', 'program.exe' if os.name == 'nt' else 'program')
C6_FIRMWARE = os.path.join(HERE, '.pio', 'build', 'esp32c6', 'firmware.bin')
PASSWORD, WEB = 'test-pass', 18080
MAC, FOLDER = '020000000055', '02-00-00-00-00-55'
failures = []


def check(name, ok, detail=''):
    print(('PASS ' if ok else 'FAIL ') + name + (f'  [{detail}]' if not ok and detail != '' else ''), flush=True)
    if not ok:
        failures.append(name)


def api(method, path, body=None):
    """With the hub's own login, as its pages log in: Digest, or Basic from a hub from before Digest. A login of its own
    for each request, as the hub here may be another release from one request to the next."""
    status, _, data = send('127.0.0.1', WEB, method, path, DigestLogin('admin', PASSWORD), body, timeout=10)
    return status, data


class Program:
    """A program driven one line at a time."""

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
            if expect_start is None or out.startswith(expect_start):
                return out

    def stop(self):
        self.p.kill()
        self.p.wait()


def main():
    for exe in (HUB_EXE, SIM_EXE):
        if not os.path.exists(exe):
            sys.exit(f'missing {exe}: build it first, as this script\'s top comment says')
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as storage:
        hub = Program([HUB_EXE, '8000', storage, PASSWORD])
        node = Program([SIM_EXE])
        try:
            if hub.p.stdout.readline().strip() != 'ready':
                sys.exit('the hub did not start')

            def radio(data_hex):
                """The node's message reaches the hub; returns what the hub sent back at once, as 'MAC HEX', or ''."""
                hub.ask('last-sent', 'done last-sent')
                hub.ask(f'radio-raw {MAC} {data_hex}', 'done radio-raw')
                return hub.ask('last-sent', 'done last-sent')[len('done last-sent:'):].strip()

            # Pairing: the hub lists the node with the fingerprint the node shows, and answers it once approved.
            fingerprint = node.ask('fingerprint').split()[1]
            api('POST', '/api/pairing/open', 'x=1')
            hello = node.ask('hello 1').split()[1]
            sent = radio(hello)
            check('the hub answers the hello, to this node', sent.startswith(MAC + ' '), sent)
            check('and the node reads it as waiting for approval', node.ask('answer ' + sent.split()[-1]).startswith('waiting'))
            waiting = json.loads(api('GET', '/api/pairing')[1])['waiting']
            # The hub's may be longer, the node's being its start; approval names the one checked.
            shown = waiting[0]['fingerprint'] if waiting else ''
            check('the hub shows the fingerprint the node shows', waiting and waiting[0]['mac'] == FOLDER and shown.startswith(fingerprint), (waiting, fingerprint))
            check('the node can be approved', api('POST', '/api/pairing/approve', f'mac={FOLDER}&fingerprint={shown}')[0] == 200)
            sent = radio(hello)
            paired = node.ask('answer ' + sent.split()[-1])
            check('the node finds the hub\'s answer signed with the key both worked out', paired.startswith('paired '), paired)

            # An alert: the hub takes it, and its confirmation is the one the node waits for.
            report = node.ask('report 1 1 1 0 0').split()[1]
            confirmation = radio(report)  # already the confirmation, when the hub's next pass ran in between
            status = json.loads(api('GET', '/status')[1])
            check('the hub takes the node\'s alert', f'{FOLDER}/1' in status['active'], status)
            for _ in range(50):  # otherwise it comes once the report is saved, on the hub's next pass
                if confirmation:
                    break
                time.sleep(0.05)
                confirmation = hub.ask('last-sent', 'done last-sent')[len('done last-sent:'):].strip()
            read = node.ask(f'confirm 1 1 1 {confirmation.split()[-1]}').split()
            check('the node accepts the hub\'s sealed confirmation', confirmation.startswith(MAC) and read[0] == 'ok', confirmation)
            check('and would not take it for another report', node.ask(f'confirm 1 1 2 {confirmation.split()[-1]}') == 'bad')
            check('with it comes the hub\'s time, for the node\'s clock', len(read) == 9 and abs(int(read[1]) - time.time()) < 5, read)
            check('a first report, without the hub\'s number, is asked to prove the node is there', read[6:7] == ['1'] and read[7:8] != ['0'], read)
            fresh = [int(read[7]) if len(read) == 9 else 0]
            row = next((n for n in json.loads(api('GET', '/api/espnow')[1])['nodes'] if n['node'] == FOLDER), {})
            check('the hub shows the report was sealed', row.get('sealed') is True, row)

            def alert(counter):
                hub.ask('end-alerts', 'done end-alerts')
                confirmed = radio(node.ask(f'report 1 1 {counter} 0 {fresh[0]}').split()[1])
                for _ in range(50):
                    if confirmed:
                        break
                    time.sleep(0.05)
                    confirmed = hub.ask('last-sent', 'done last-sent')[len('done last-sent:'):].strip()
                got = node.ask(f'confirm 1 1 {counter} {confirmed.split()[-1] if confirmed else "00"}').split()
                if len(got) == 9:
                    fresh[0] = int(got[7])  # as the node keeps it, for its next report
                return got

            # Settings made on the hub, and a walk test started there, reach the node with its next confirmation.
            api('POST', f'/api/node-settings?path={FOLDER}', 'every=3600&repeat=4')
            api('POST', f'/api/walk-test?path={FOLDER}', 'go=1')
            read = alert(2)
            check('settings made on the hub reach the node', read[:1] == ['ok'] and read[2:4] == ['3600', '4'], read)
            check('and so does a walk test', read[:1] == ['ok'] and 590 <= int(read[4]) - int(read[1]) <= 600, read)
            check('a report with the hub\'s number is taken as the node being there', read[6:7] == ['0'], read)

            # The node's info: the hub shows it, and works out the silent time from it. It carries the hub's number, as the
            # board's does, so a recording of it does not count later.
            recorded = node.ask(f'info 21600 1 RCWL-0516 sim {fresh[0]}').split()[1]
            radio(recorded)
            row = next((n for n in json.loads(api('GET', '/api/espnow')[1])['nodes'] if n['node'] == FOLDER), {})
            check('the hub takes the node\'s sealed info', (row.get('sensor'), row.get('version'), row.get('every'), row.get('saving')) == ('RCWL-0516', 'sim', 21600, True), row)
            check('and its silent time follows it', row.get('silentAfter') == 21600 + 5400, row)
            check('with why it restarted, how often, its chip and how long the last alert took',
                  (row.get('restart'), row.get('restarts'), row.get('chip'), row.get('responseMs')) == ('brownout', 2, 'ESP32-C6', 150), row)

            # Hardware set on the hub's Sensors page: the next confirmation says so, the node asks, and takes the answer.
            def tree_node():
                return next((n for n in json.loads(api('GET', '/api/tree')[1])['nodes'] if n['mac'] == FOLDER), {})

            check('the hub shows the hardware the node says it runs', tree_node().get('hwRuns') == '0,3,2,255,255,0', tree_node())
            code, reply = api('POST', f'/api/node-hardware?path={FOLDER}', 'sensor=4&sensorPin=3&tamperPin=4&batteryPin=1&cell=1')
            check('hardware for the node can be set on the hub', code == 200, reply)
            read = alert(3)
            check('the next confirmation says the hub has other hardware settings', read[:1] == ['ok'] and read[8:9] == ['1'], read)
            answer = radio(node.ask('hwask').split()[1])
            taken = node.ask('hw ' + (answer.split()[-1] if answer else '00'))
            check('the node asks, and takes the settings the hub answers with', taken == 'hw 1,4,3,4,1,1', (answer, taken))
            check('but not the same answer played back again', node.ask('hw ' + answer.split()[-1]).startswith('refused'))
            radio(node.ask(f'info 21600 1 HC-SR501 sim {fresh[0]}').split()[1])
            check('its next info says it runs them, and the page shows so', tree_node().get('hwRuns') == '1,4,3,4,1,1', tree_node())
            read = alert(4)
            check('and the confirmations stop asking', read[:1] == ['ok'] and read[8:9] == ['0'], read)
            radio(recorded)  # the info from before, played back with its old number
            check("the node's info played back later is ignored", tree_node().get('hwRuns') == '1,4,3,4,1,1'
                  and next((n for n in json.loads(api('GET', '/api/espnow')[1])['nodes'] if n['node'] == FOLDER), {}).get('sensor') == 'HC-SR501', tree_node())

            # A solar charger's state and the battery's voltage, after the info's extras: the hub shows them.
            radio(node.ask(f'info 21600 1 HC-SR501 sim {fresh[0]} extras solar').split()[1])
            row = next((n for n in json.loads(api('GET', '/api/espnow')[1])['nodes'] if n['node'] == FOLDER), {})
            solar = row.get('solar') or {}
            if 'takesSolar' not in row:  # a hub from before the solar forecast, as versions_check runs against
                print("SKIP the hub takes the node's charging and battery voltage: this hub is from before solar")
            else:
                check("the hub takes the node's charging and battery voltage", row.get('takesSolar') is True and solar.get('charge') == 'charging'
                      and solar.get('mv') == 3920, row)

            # An update: this project's own C6 firmware, put on the hub, fetched by the node part by part.
            if not os.path.exists(C6_FIRMWARE):
                print('SKIP the update: build the esp32c6 environment first')
            else:
                # Signed as a node's firmware, with the test key the hub's PC build trusts in place of the project's.
                sys.path.insert(0, os.path.join(HUB_DIR, 'tools'))
                import sign_firmware
                from cryptography.hazmat.primitives import serialization
                with open(os.path.join(HUB_DIR, 'test', 'firmware-test-key.pem'), 'rb') as f:
                    test_key = serialization.load_pem_private_key(f.read(), password=None)
                raw = open(C6_FIRMWARE, 'rb').read()
                code, reply = api('PUT', '/api/node-firmware', raw)
                check('the hub refuses this project\'s firmware unsigned', code == 400 and b'not signed' in reply, reply)
                image = sign_firmware.sign(raw, test_key, node=True)
                code, reply = api('PUT', '/api/node-firmware', image)
                version = json.loads(reply).get('version', '') if code == 200 else ''
                check('the hub takes this project\'s firmware for the C6 and finds its version', code == 200 and json.loads(reply).get('chip') == 'ESP32-C6' and version, reply)
                radio(node.ask(f'info 7200 0 RCWL-0516 sim {fresh[0]}').split()[1])  # no longer saving its battery
                read = alert(5)
                check('a node on another version is told an update is ready', read[:1] == ['ok'] and read[5] == '1', read)

                def ask(number, offset):
                    hub.ask('all-sent', 'done all-sent')
                    hub.ask(f'radio-raw {MAC} {node.ask(f"ask {number} {offset}").split()[1]}', 'done radio-raw')
                    sent = hub.ask('all-sent', 'done all-sent')[len('done all-sent:'):].strip()
                    parts = []
                    for message in sent.split(';') if sent else []:
                        got = node.ask('part ' + message.split()[1]).split()
                        if got[0] == 'part':
                            parts.append((int(got[1]), int(got[2]), int(got[3]), bytes.fromhex(got[4]) if len(got) > 4 else b''))
                    return parts

                described = ask(0, 4294967295)
                check('asked, the hub describes the update with the version it found', len(described) == 1 and described[0][3].decode() == version
                      and described[0][1] == len(image), described[:1])
                number, fetched, started = described[0][0] if described else 0, b'', time.time()
                while len(fetched) < len(image):
                    parts = ask(number, len(fetched))
                    if not parts:
                        break
                    for n, size, offset, data in parts:
                        if offset == len(fetched):
                            fetched += data
                check(f'the node fetches all {len(image)} bytes, each part signed for it', fetched == image, (len(fetched), len(image)))
                # What the node checks before it runs the update (node_update.cpp): the signature, as a node's, and the
                # release number, not lower than its own.
                import hashlib
                try:
                    test_key.public_key().verify(fetched[-72:-8], sign_firmware.NODE_CONTEXT + hashlib.sha512(fetched[:-72]).digest())
                    good = fetched[-84:-80] == sign_firmware.built_release(node=True).to_bytes(4, 'little') and fetched[-80:-72] == sign_firmware.RELEASE_MAGIC
                except Exception:
                    good = False
                check('and what it fetched is signed as a node\'s firmware, with this release\'s number', good)
                print(f'     ({len(image) // 800 + 1} asks, {time.time() - started:.1f} s through the PC build)')
        finally:
            hub.stop()
            node.stop()
    print(f'\n{len(failures)} failure(s)' if failures else '\nall passed')
    sys.exit(1 if failures else 0)


main()
