# Architecture follow-up — 2026-10-08

## Changes

The follow-up resolves concrete coupling and lifecycle problems identified after
first-pass hardening; it preserves existing project formats and robot G-code.

| Finding | Change |
| --- | --- |
| Large UI/interpreter implementation files | Coherent implementation units, with the existing facade retained; immutable G-Script program indexing extracted into `DeltaX::Language` |
| Interpreter depended on `SoftwareManager`/UI | RAII activity ticket and direct domain dependencies; analyzer/editor/interpreter share lexical helpers |
| Calibration math knew the workspace singleton | Pure JSON codec and `DeltaX::Calibration`; separate `CameraCalibrationStore` adapter; malformed profiles rejected without replacing valid output |
| UI manipulated worker sockets | Queued network commands and image delivery, locked endpoint snapshot, worker-affinity regression test |
| Stalled capture blocked close indefinitely | Bounded worker preflight retains the cell on timeout, disables new program admission, identifies the pending worker, and supports retry |
| Posted StopCapture bypassed the new deadline | Reproduced with a deliberately stalled real camera worker; asynchronous release/reset and closing guards remove the blocking GUI call |
| Processing cleanup could delete a thread after a timed-out join | Join completes before thread deletion; the enclosing worker preflight controls GUI timeout |
| Invalid restore could quiesce a healthy workspace | Backup validation before quiescence; disk failure after quiescence rebuilds views from the preserved in-memory workspace |
| Regression evidence was ephemeral | Repeat/case/report options, per-run binary hashes and logs; CI evidence upload on every platform |

## Verification

Local execution uses macOS ARM64 / Qt 6.10.1:

- Desktop Release CMake build and the qmake integration build passed.
- Both QtCore CTest suites passed in Debug and with address/undefined-behavior
  sanitizers enabled.
- The initial full regression passed 24 QtTest suites (632 passes, including
  setup/cleanup), plus three DXV1 Python tests. After adding the disk-conflict
  regression, the final focused selection passed three times (18 QtTest passes).
- Five earlier lifecycle repetitions passed, including 60 deletions of cells with
  active scripts. The later focused repetitions also include the stalled-camera,
  active-cell teardown and restore cases.
- Twelve contributor-tooling tests passed, including rejected architecture
  regressions, hung-test deadlines and preservation of logs across repeated runs.
- Repository, architecture, release metadata, English and whitespace gates passed.

The final full-suite report is `build/hardening3-release-tests.json`; focused and
stress reports are `build/hardening3-final-integration.json` and
`build/hardening3-shutdown-soak.json`. The runner keeps unique logs per invocation
and iteration. These are local generated evidence, not source dependencies.
Optional real YOLO, live Orange Pi and industrial-camera vendor tests remain
explicit skips when their model/endpoint/plugin is absent.

The local package candidate is under
`dist/DeltaXSoftware-macOS-arm64-20261008-hardening`, with SHA-256 manifests and
isolated startup/G-Script checks. It uses ad-hoc signing and is not notarized.

## Limits that code changes cannot certify

- Windows/Linux CI is configured, but must actually execute successfully on those
  hosts; this local macOS run cannot stand in for those results.
- Hardware disconnects, physical power loss, calibration accuracy and continuous
  production load require the real cell. Follow the acceptance matrix below.
- A worker close timeout preserves ownership; it does not kill a stuck native SDK.
  Direct destructor calls still synchronously join, and third-party plugin cleanup
  can block. Full containment of arbitrary vendor hangs requires a separate-process
  adapter per vendor and its protocol/driver contract; that is not implemented here.
- Fixing a concrete lifetime race and passing repeated shutdown/sanitizer tests
  does not prove that every historical crash has the same root cause.
- The facade classes still share mutable UI state. Their source split improves
  navigation; the four library boundaries and narrow adapters provide actual
  dependency separation. Further extraction should follow a concrete feature or
  failure, rather than adding another framework.

[Architecture and ownership](architecture.md) ·
[Reproduction commands](../tests/README.md) ·
[Customer-cell acceptance](customer-cell-acceptance.md)
