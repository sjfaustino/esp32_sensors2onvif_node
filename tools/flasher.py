"""Flashes a node from the browser, and prints its label with its fingerprint.

  python tools/flasher.py              # the newest release's firmware, downloaded with gh
  python tools/flasher.py v0.1.0       # that release's
  python tools/flasher.py --local      # this checkout's own builds: pio run -e esp32c6 (and the other boards) first
  python tools/flasher.py --site v0.4.0 ASSETS OUT   # the install page on GitHub Pages, from that release's files

Most people need none of these: https://sjfaustino.github.io/esp32_sensors2onvif_node/ is the same page, for the
newest release, built by .github/workflows/pages.yml with --site. ASSETS holds the release's -full.bin files and its
SHA256SUMS, as `gh release download` leaves them; each file is checked against SHA256SUMS before it goes on the site.

It serves a page on http://localhost:8765 and opens it. In Chrome or Edge, plug the board in by USB, choose its kind,
and press Flash: ESP Web Tools writes the whole firmware, the -full.bin, at address 0. Then press Read its fingerprint:
the page restarts the node and reads the fingerprint it prints, and makes its label, to print and stick on the node, so
pairing is checked against the label without a serial monitor. Browsers allow the USB port only to a page on https or,
as here, on localhost. Ctrl+C stops it.
"""
import functools
import hashlib
import http.server
import json
import os
import shutil
import subprocess
import sys
import threading
import webbrowser

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PORT = 8765
BOARDS = [  # PlatformIO environment, ESP Web Tools' chip family, what the page calls it
    ('esp32c6', 'ESP32-C6', 'ESP32-C6 DevKitC-1'),
    ('esp32c3', 'ESP32-C3', 'ESP32-C3 SuperMini'),
    ('esp32c3_oled', 'ESP32-C3', 'ESP32-C3 with the 0.42" screen'),
    ('esp32dev', 'ESP32', 'Classic ESP32 DevKit'),
]
PAGE = r'''<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Flash a sensors2onvif node</title>
<script type="module" src="https://unpkg.com/esp-web-tools@10.1.0/dist/web/install-button.js?module"></script>
<style>
  body { font: 15px/1.45 system-ui, sans-serif; margin: 0 auto; max-width: 640px; padding: 24px 16px; color: #1b1f24; }
  h1 { font-size: 22px; margin: 0 0 4px; }
  .note { color: #5a636d; font-size: 14px; }
  .card { border: 1px solid #d8dde3; border-radius: 8px; padding: 16px 18px; margin: 16px 0; }
  .card h2 { font-size: 16px; margin: 0 0 8px; }
  label { display: block; margin: 6px 0; }
  button { font: inherit; font-size: 14px; padding: 6px 14px; border-radius: 6px; border: 1px solid #b9c0c8; background: #fff; cursor: pointer; }
  button.primary { background: #3b6fd4; border-color: #3b6fd4; color: #fff; }
  #log { font: 12px ui-monospace, monospace; white-space: pre-wrap; max-height: 160px; overflow: auto; background: #f5f5f5; padding: 8px; border-radius: 6px; }
  #label { width: 62mm; border: 1px dashed #8a929b; padding: 4mm; margin: 12px 0; }
  #label .what { font-size: 11px; }
  #label .fp { font: bold 17px ui-monospace, monospace; letter-spacing: 0.5px; margin: 2px 0; }
  #label .light { font-size: 9px; line-height: 1.35; margin-top: 3px; border-top: 1px solid #b9c0c8; padding-top: 3px; }
  /* Left out of the print, not just hidden, so the page's own length cannot add blank sheets after the label. */
  @media print { body.printingLabel > :not(#label) { display: none !important; } body.printingLabel > #label { margin: 0; border: 0; } }
</style></head><body>
<h1>Flash a sensors2onvif node</h1>
<p class="note">Firmware __VERSION__. In Chrome or Edge, on a computer, with the board plugged in by a USB cable that carries data: some carry only power. <a href="https://github.com/sjfaustino/esp32_sensors2onvif_node#quickstart-one-node-one-sensor">What to do next</a>: pair it on the hub, choose its hardware there, and walk-test it.</p>
<section class="card"><h2>1. Flash it</h2>
<p class="note">Its whole firmware, written at address 0: a blank board, or one to start again from scratch, which forgets its hub and its settings.</p>
__CHOICES__
<esp-web-install-button id="install" manifest="__FIRST__.json"><button slot="activate" class="primary">Flash</button></esp-web-install-button>
</section>
<section class="card"><h2>2. Read its fingerprint and print its label</h2>
<p class="note">The page restarts the node and reads the fingerprint it prints as it starts, to check when the hub's Nodes and pairing page lists it.</p>
<button id="read" class="primary">Read its fingerprint</button>
<div id="log" hidden></div>
<div id="label" hidden><div class="what">sensors2onvif node <span id="lbBoard"></span>, __VERSION__</div><div class="fp" id="lbFp"></div><div class="what">Approve on the hub only if it shows this fingerprint.</div>
<div class="light">Its light after a report: 3 green strong, 2 yellow fair, 1 red weak signal; red 1 s, the hub did not confirm.<br>
Pairing: 1 yellow, looking for the hub; 2 yellow, approve it on the hub; 3 green, paired.</div></div>
<button id="print" hidden>Print the label</button>
</section>
<script>
  const boards = __BOARDS__;
  for (const r of document.querySelectorAll("input[name=board]"))
    r.onchange = () => document.getElementById("install").setAttribute("manifest", r.value + ".json");
  // Printed alone: moved to the top of the page while printing, where nothing else is laid out, then put back.
  document.getElementById("print").onclick = () => {
    const label = document.getElementById("label"),
      home = label.parentNode,
      next = label.nextSibling;
    document.body.append(label);
    document.body.classList.add("printingLabel");
    addEventListener(
      "afterprint",
      () => {
        document.body.classList.remove("printingLabel");
        home.insertBefore(label, next);
      },
      { once: true },
    );
    print();
  };
  document.getElementById("read").onclick = async () => {
    const log = document.getElementById("log");
    log.hidden = false;
    log.textContent = "";
    if (!("serial" in navigator)) {
      log.textContent = "This browser cannot reach the USB port: use Chrome or Edge.";
      return;
    }
    let port;
    try {
      port = await navigator.serial.requestPort();
      await port.open({ baudRate: 115200 });
      // A short pulse on RTS restarts the chip, as its reset button would.
      await port.setSignals({ dataTerminalReady: false, requestToSend: true });
      await new Promise((r) => setTimeout(r, 120));
      await port.setSignals({ dataTerminalReady: false, requestToSend: false });
      const reader = port.readable.getReader(), text = new TextDecoder();
      let seen = "", found = null;
      const until = Date.now() + 15000;
      while (!found && Date.now() < until) {
        const { value, done } = await Promise.race([reader.read(), new Promise((r) => setTimeout(() => r({ value: null }), 1000))]);
        if (done) break;
        if (value) {
          seen += text.decode(value);
          log.textContent = seen.slice(-2000);
          found = /fingerprint ([0-9A-F]{4}(?:-[0-9A-F]{4}){2,4})/.exec(seen);
        }
      }
      reader.releaseLock();
      await port.close();
      if (!found) {
        log.textContent += "\nNo fingerprint within 15 s: is it flashed, and is this its port?";
        return;
      }
      const chosen = document.querySelector("input[name=board]:checked");
      document.getElementById("lbBoard").textContent = boards[chosen ? chosen.value : "__FIRST__"];
      document.getElementById("lbFp").textContent = found[1];
      document.getElementById("label").hidden = false;
      document.getElementById("print").hidden = false;
    } catch (e) {
      log.textContent += "\n" + e.message;
      try { await port.close(); } catch (e2) {}
    }
  };
</script></body></html>
'''


def firmware(args):
    """The folder with each board's -full.bin as BOARD-full.bin, and the version they are."""
    if args == ['--local']:
        out = os.path.join(ROOT, '.pio', 'flasher', 'local')
        os.makedirs(out, exist_ok=True)
        for env, _, _ in BOARDS:
            built = os.path.join(ROOT, '.pio', 'build', env, 'firmware.factory.bin')
            if os.path.exists(built):
                shutil.copyfile(built, os.path.join(out, env + '-full.bin'))
        version = subprocess.run(['git', 'describe', '--tags', '--always', '--dirty=-modified'], cwd=ROOT, capture_output=True, text=True).stdout.strip()
        return out, version
    tag = args[0] if args else subprocess.run(['gh', 'release', 'view', '--json', 'tagName', '--jq', '.tagName'], cwd=ROOT,
                                              capture_output=True, text=True).stdout.strip()
    if not tag:
        sys.exit('No release found: is gh logged in? Or use --local with your own builds.')
    out = os.path.join(ROOT, '.pio', 'flasher', tag)
    os.makedirs(out, exist_ok=True)
    subprocess.run(['gh', 'release', 'download', tag, '--pattern', '*-full.bin', '--dir', out, '--clobber'], cwd=ROOT, check=True)
    # sensors2onvif-node-v0.4.0-esp32c6-full.bin, as BOARD-full.bin; sensor-node-... from releases before 0.4.0
    for env, _, _ in BOARDS:
        for prefix in ('sensors2onvif-node', 'sensor-node'):
            name = f'{prefix}-{tag}-{env}-full.bin'
            if os.path.exists(os.path.join(out, name)):
                os.replace(os.path.join(out, name), os.path.join(out, env + '-full.bin'))
                break
    return out, tag


def site(tag, assets, out):
    """The install page's folder, from a release's files: each board's -full.bin, checked against SHA256SUMS first, as
    BOARD-full.bin. The files are copied because a page cannot fetch a release's downloads from another site."""
    sums = {}
    with open(os.path.join(assets, 'SHA256SUMS'), encoding='utf-8') as f:
        for line in f:
            digest, _, name = line.strip().partition('  ')
            sums[name.strip()] = digest.strip()
    os.makedirs(out, exist_ok=True)
    for env, _, _ in BOARDS:
        names = [f'{prefix}-{tag}-{env}-full.bin' for prefix in ('sensors2onvif-node', 'sensor-node')]  # as firmware()
        name = next((n for n in names if os.path.exists(os.path.join(assets, n))), None)
        if not name:
            continue
        path = os.path.join(assets, name)
        with open(path, 'rb') as f:
            data = f.read()
        if hashlib.sha256(data).hexdigest() != sums.get(name):
            sys.exit(f"{name} does not match the release's SHA256SUMS")
        with open(os.path.join(out, env + '-full.bin'), 'wb') as f:
            f.write(data)
    return out, tag


def write_page(folder, version):
    """The page and ESP Web Tools' manifest for each board in folder; the boards it has."""
    boards = [b for b in BOARDS if os.path.exists(os.path.join(folder, b[0] + '-full.bin'))]
    if not boards:
        sys.exit('No firmware to flash in ' + folder)
    for env, family, _ in boards:
        with open(os.path.join(folder, env + '.json'), 'w') as f:
            json.dump({'name': 'sensors2onvif node', 'version': version, 'new_install_prompt_erase': True,
                       'builds': [{'chipFamily': family, 'parts': [{'path': env + '-full.bin', 'offset': 0}]}]}, f)
    choices = ''.join(f'<label><input type="radio" name="board" value="{env}"{" checked" if i == 0 else ""}> {name}</label>'
                      for i, (env, _, name) in enumerate(boards))
    page = (PAGE.replace('__CHOICES__', choices).replace('__FIRST__', boards[0][0]).replace('__VERSION__', version)
            .replace('__BOARDS__', json.dumps({env: name for env, _, name in boards})))
    with open(os.path.join(folder, 'index.html'), 'w', encoding='utf-8') as f:
        f.write(page)


def main():
    if sys.argv[1:2] == ['--site']:
        if len(sys.argv) != 5:
            sys.exit(__doc__)
        folder, version = site(*sys.argv[2:])
        write_page(folder, version)
        print('site for', version, 'in', folder)
        return
    folder, version = firmware(sys.argv[1:])
    write_page(folder, version)
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=folder)
    server = http.server.ThreadingHTTPServer(('127.0.0.1', PORT), handler)  # this computer only
    url = f'http://localhost:{PORT}/'
    print(f'Flashing {version} from {url}  (Ctrl+C stops it)')
    threading.Timer(0.5, lambda: webbrowser.open(url)).start()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
