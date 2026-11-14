"""Checks that this node's message code and the hub's understand each other: the node's PC build (env sim) against the
hub's PC build (env host in the hub's project), with this script carrying the messages between them as the radio would.

    pio run -e sim                                  # here
    pio run -e host -d ../esp32_sensors2onvif        # the hub
    python tools/hub_check.py [path to the hub's project]

It pairs the node, sends an alert, checks the hub's confirmation, the way a node on the board does, and sends its info."""
import base64, http.client, json, os, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HUB_DIR = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '..', 'esp32_sensors2onvif')
HUB_EXE = os.path.join(HUB_DIR, '.pio', 'build', 'host', 'program.exe' if os.name == 'nt' else 'program')
SIM_EXE = os.path.join(HERE, '.pio', 'build', 'sim', 'program.exe' if os.name == 'nt' else 'program')
PASSWORD, WEB = 'test-pass', 18080
MAC, FOLDER = '020000000055', '02-00-00-00-00-55'
failures = []


def check(name, ok, detail=''):
    print(('PASS ' if ok else 'FAIL ') + name + (f'  [{detail}]' if not ok and detail != '' else ''), flush=True)
    if not ok:
        failures.append(name)


def api(method, path, body=None):
    c = http.client.HTTPConnection('127.0.0.1', WEB, timeout=10)
    c.request(method, path, body, {'Authorization': 'Basic ' + base64.b64encode(f'admin:{PASSWORD}'.encode()).decode()})
    r = c.getresponse()
    return r.status, r.read()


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
            check('the hub shows the fingerprint the node shows', waiting and waiting[0]['mac'] == FOLDER and waiting[0]['fingerprint'] == fingerprint, (waiting, fingerprint))
            check('the node can be approved', api('POST', '/api/pairing/approve', f'mac={FOLDER}')[0] == 200)
            sent = radio(hello)
            paired = node.ask('answer ' + sent.split()[-1])
            check('the node finds the hub\'s answer signed with the key both worked out', paired.startswith('paired '), paired)

            # An alert: the hub takes it, and its confirmation is the one the node waits for.
            report = node.ask('report 1 1 1 0').split()[1]
            confirmation = radio(report)  # already the confirmation, when the hub's next pass ran in between
            status = json.loads(api('GET', '/status')[1])
            check('the hub takes the node\'s alert', f'{FOLDER}/1' in status['active'], status)
            for _ in range(50):  # otherwise it comes once the report is saved, on the hub's next pass
                if confirmation:
                    break
                time.sleep(0.05)
                confirmation = hub.ask('last-sent', 'done last-sent')[len('done last-sent:'):].strip()
            check('the node accepts the hub\'s confirmation', confirmation.startswith(MAC) and node.ask(f'confirm 1 1 1 {confirmation.split()[-1]}') == 'ok', confirmation)
            check('and would not take it for another report', node.ask(f'confirm 1 1 2 {confirmation.split()[-1]}') == 'bad')

            # The node's info: the hub shows it, and works out the silent time from it.
            radio(node.ask('info 21600 1 RCWL-0516').split()[1])
            row = next((n for n in json.loads(api('GET', '/api/espnow')[1])['nodes'] if n['node'] == FOLDER), {})
            check('the hub takes the node\'s info', (row.get('sensor'), row.get('version'), row.get('every'), row.get('saving')) == ('RCWL-0516', 'sim', 21600, True), row)
            check('and its silent time follows it', row.get('silentAfter') == 21600 + 5400, row)
        finally:
            hub.stop()
            node.stop()
    print(f'\n{len(failures)} failure(s)' if failures else '\nall passed')
    sys.exit(1 if failures else 0)


main()
