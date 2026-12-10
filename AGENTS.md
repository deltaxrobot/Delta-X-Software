# Working in this repository

Read this before changing anything. It is the short form of
[CONTRIBUTING.md](CONTRIBUTING.md), [docs/architecture.md](docs/architecture.md)
and [docs/development.md](docs/development.md). If they disagree, those files
win; fix this one.

Delta X Software is a Qt 6 / C++17 desktop application. It controls Delta X
robots, conveyors, encoders, sliders and cameras, and runs G-Script programs.
The devices are real machines: a wrong command can damage equipment or hurt
someone.

## Commands

```bash
python tools/bootstrap.py doctor            # check the toolchain
cmake --preset developer-release            # configure the application
cmake --build --preset developer-release --parallel 2
python tools/run-tests.py --test control_plane   # one suite
python tools/run-tests.py                   # every suite
python tools/check-repository.py            # repository policy, English-only
```

Pass `--qt-bin <Qt kit>/bin` to the test runner when Qt is not found.
CMake builds the application. qmake builds `tests/` and `simulator/`; the test
runner drives it. Both build systems glob `src/*.cpp` and `include/*.h`, so a
new source file needs no list edit. A new test suite must be added to
`tools/run-tests.py` and `tests/tests.pro`, and its `.pro` must end with
`include(../common/test_isolation.pri)` so it never writes the operator's
settings.

## Layout

| Path | Contents |
| --- | --- |
| `include/`, `src/` | Application headers and sources |
| `src/device/`, `include/device/` | Device workers: robot, conveyor, encoder, slider, camera |
| `ui/` | Qt Designer forms |
| `plugin/`, `sdk/` | Plugins and the plugin API |
| `simulator/` | Virtual device simulator (TCP and virtual serial ports) |
| `tests/<suite>/` | One QtTest project per module |
| `tools/` | Bootstrap, test runner, policy checks, packaging |
| `docs/` | Operator and developer documentation |

## Rules that must always hold

1. **Device commands go through `DeviceCommandBroker`** with an owner and an
   origin. Nothing else calls `DeviceManager::SendGcode`. Replies return only
   to the owner of the request.
2. **Robot replies carry no request ID.** They are matched to commands by
   order only. A reply that arrives late can be taken for the answer to the
   next command, so never assume a late `Ok` cannot come. Facts the broker
   relies on:
   - `Position`, `PositionOffset`, `Angle`, `DeltaState` and `IsDelta` are
     answered at once, even while a move runs.
   - `G` and `M` commands are queued by the firmware and each ends with one
     `Ok`. `G28` and `M85` are followed by a position read.
   - Reopening the serial port resets a Delta X 2 controller and loses its
     position. Do not reconnect to clear a software state.
3. **Tests and agents never move real hardware.** Use the simulator or a fake
   device in the test. Moving a real robot is the operator's decision.
4. **`RobotWindow` and `GcodeScript` are legacy monoliths.** Do not add device,
   tracking, vision or G-Script logic to them. Put new behavior in its own
   class with a test, and let `RobotWindow` only create it and connect it.
   When you fix something inside a monolith, move that piece out if you can
   do so safely. `config/monolith-budget.json` holds their line counts and
   the repository check fails when one grows. After you move code out, run
   `python tools/check-monoliths.py --lower` so the lines cannot come back.
   Never raise a budget and never squeeze code to fit it.
5. **Threads.** Widgets live on the GUI thread. Serial and socket objects live
   on their device worker. Cross-thread calls use queued signals or
   `QMetaObject::invokeMethod`.
6. **Shared runtime data** goes through `VariableManager` with an explicit
   project scope and persistence policy.
7. **English is the canonical language** for file names, comments, UI text,
   logs, documentation and tests. `tools/check-english.py` enforces it.
8. **A software stop is not a safety function.** It does not replace an
   E-stop, STO or a safety PLC.

## Making a change

1. One concern per change. Do not mix a feature with a cleanup or a
   repository-wide reformat. Format only the code you touch
   (`.clang-format`).
2. Add or update a test in `tests/<suite>/` for every behavior change,
   including the timeout, cancellation and fault paths.
3. Update the operator documentation in `docs/` and add an entry under
   **Unreleased** in `CHANGELOG.md` for anything a user can see.
4. Never leave a failing test. Fix it, or say plainly why it fails and who
   owns it. A red suite hides the next regression.
5. Keep commits small and self-contained, on a feature branch. Do not leave
   finished work uncommitted in the working tree, and do not let two sessions
   edit the same checkout at once: use a separate worktree.
6. Do not commit build output, logs, settings, tokens or machine-specific
   paths.

## Before you say a change is done

- The application builds.
- The suites for the code you touched pass; run the whole runner before a
  release.
- `python tools/check-repository.py` passes.
- State what was checked only with the simulator or a fake device, and what
  still needs a session on real hardware.
