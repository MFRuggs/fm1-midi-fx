# The MIDI Moth app

What it does and how to use it: [the project's README](../README.md).

- `fxcore.c/.h`: the effects, plain C
- `app.c`, `app.h`: the FM-1 side: MIDI in and out, pages and knobs, settings
- `game.c`: Moth Run
- `tests/core_test.c`: the core on the computer:
  `cc -std=c99 -I. -o /tmp/core_test tests/core_test.c fxcore.c && /tmp/core_test`
- `tests/*.txt`: the app in the simulator. From the project's folder: `tools/build.py midifx --host` (needs Pillow),
  then `midifx/build/host/midimoth_host midifx/tests/basic.txt midifx/build/host`
