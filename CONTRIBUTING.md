# Contributing

The node speaks the hub's messages, from its project in `hub/`, a git submodule pinned to one of its commits: after
cloning, run `git submodule update --init`. A change to the messages is made in the hub's project first, then the pin is
moved here.

## Checks

CI runs these on every push; run them before you push:

```
pio test -e native            # the unit tests: the messages, and every decision a wake and an update make
pio run -e esp32c6            # the firmware for your board; CI builds every board and the test modes
pio run -e sim                # then, with the hub's PC build (pio run -e host -d hub):
python tools/hub_check.py     # the node's message code against the hub, as the radio would carry it
python tools/versions_check.py  # and against the releases before, of the node and of the hub, as the field mixes them
pio run -e sim -t compiledb   # then python tools/tidy.py: clang-tidy's checks, as .clang-tidy lists them
python tools/coverage.py      # how much of lib/nodeproto the unit tests run: .pio/coverage/report/index.html
```

C++ follows `.clang-format` (`clang-format -i` on what you changed); `python hub/tools/precheck.py --root .` checks it as
CI does, and runs before each push once you have run `git config core.hooksPath tools/hooks`. What a wake decides goes in `lib/nodeproto`, with
the board behind `NwBoard` and the flash behind `NpFlash`, so the PC tests can run it; `src/` is the board.

## Releases

A release is a tag such as `v0.1.0` on `main`, with its section in [CHANGELOG.md](CHANGELOG.md). Pushing the tag builds
every board, signs each update file as a node's with the `FIRMWARE_SIGNING_KEY` secret, and publishes them with
`SHA256SUMS`. A node takes no update older than its own release, and none not signed with the key in
`src/node_update.cpp`.
