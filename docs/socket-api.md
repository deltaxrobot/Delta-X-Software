# Socket API

Use the TCP socket to integrate Delta X Software with a PLC gateway, MES, external controller, inspection application or custom dashboard. Each open cell owns an independent address, access key, programs, devices and Object Detector. Read the address shown in Setup; do not assume every cell uses port 8844.

## 1. Enable access

1. Open the target cell in **Setup** and click **Socket** in the fixed service bar.
2. Use **Read only** for monitoring; **Read / Write** for external variables and saved program edits; **Full control** for device commands, starting/stopping jobs and vision/pocket ownership.
3. For an application on another computer, select **LAN access** and choose the reachable **Network** address. Keep both computers on a trusted private network. The displayed address must be reachable from the client.
4. Click **Apply**, then **Copy** beside **Key**. Applying settings replaces the key and disconnects existing clients, including external vision clients. Supply the new key through an environment variable in your application.
5. Connect, read the `deltax\n` greeting, and authenticate using DXS1.

DXS1 starts in Read only with a fresh key on every application restart. Socket access and Web Control phone access have independent keys and endpoints. Socket LAN settings apply to the current session. The legacy application-wide network preference can also select the initial bind address; check the displayed address after restart.

The socket is plain TCP. DXS1 uses an access key, not transport encryption. Use a private network or an SSH/VPN tunnel when connecting between sites. Legacy DXV1 vision input shares this port and does not use the DXS1 key; grant network access only to trusted producers. Enabling DXS1 Full control does not enable legacy GScript/Event/variable mutation.

## 2. Wire format

Every request and response is UTF-8 JSON with a byte-length header:

```text
DXS1 <number of JSON bytes>\n<JSON object>
```

No trailing newline is required after JSON. Assemble TCP packets until the complete header and payload arrive. Multiple frames may arrive together. Use UTF-8 byte length, not character count. Do not mix DXS1, DXV1, HTTP or legacy text on one connection.

```json
{
  "id": "1",
  "method": "auth",
  "params": {
    "token": "YOUR_KEY"
  }
}
```

```json
{
  "id": "1",
  "ok": true,
  "result": {
    "session": "socket/...",
    "mode": "read",
    "protocol": "DXS1"
  }
}
```

Use positive integer **strings** for IDs, increasing within each connection. Responses may finish out of order. A retry with the same ID and identical content returns the cached completion or waits for the original; it does not repeat the action. Reusing an ID with changed content returns `id_conflict`. IDs older than the retained window return `stale_id`. The last 256 completions are retained, subject to a byte budget. A reconnect creates a new session: never blindly replay a motion or start command after losing a connection. Read cell/device state first.

Errors have a stable machine-readable code:

```json
{
  "id": "4",
  "ok": false,
  "error": {
    "code": "forbidden",
    "message": "Enable the required access mode on the desktop."
  }
}
```

Limits: 1 MiB per JSON message, 64 pending requests per connection, 256 pending requests per cell, 64 socket connections. Controlled stops have 16 additional reserved request slots. Slow readers are disconnected. Requests must reach the cell controller within 3 seconds; an accepted asynchronous operation has a completion deadline of 125 seconds. A successful device response reports the controller reply, not physical verification of a successful pick or placement.

## 3. Discover and monitor

Call `api.describe` for methods, permissions, event topics and limits. `ping` checks transport availability. All methods except `auth` require authentication.

| Method | Parameters | Result |
| --- | --- | --- |
| `cell.state` | none | Cell state, recovery/fault, program states, camera health, production, robot positions and reported outputs |
| `devices.list` | none | Cell device IDs, type and connection status |
| `programs.list` | none | Worker indices, names, states, source revision and saved status |
| `programs.get` | `index` | Name, source, path, index and revision |
| `variables.list` | Optional `prefix`, `offset`, `limit` (1–1000) | Cell-relative keys, total and offset |
| `variables.get` | `key` | Value and existence; missing values return null |
| `vision.status` | none | Camera and conveyor pocket planner readiness |
| `events.subscribe` | `topics` array | Active topic subscriptions |
| `events.unsubscribe` | `topics` array | Remaining subscriptions |

Read variable keys without `#` or the cell scope prefix. For example, `External.Order` belongs only to this cell. Read dynamic tracking properties with the same variable paths used by G-Script; computed object properties may return a value even if `exists` is false because they are not stored scalar keys. `variables.get` also returns the stored Qt type name. Native points/vectors use numeric arrays; rectangles use `[x,y,width,height]`, matrices use `[m11,m12,m21,m22,dx,dy]`, transforms use nine row-order components, polygons use arrays of points, and binary data uses `{encoding:"base64",data:"..."}`. Integers outside the exact JSON numeric range are strings.

Topics are `state`, `variables`, `device`, `program`, `vision`. State snapshots arrive every 500 ms. Device events report dispatches and controller responses; vision events report claim/pocket cycle changes. Program events report cell state transitions; `cell.state` includes individual worker status. Variable events carry `key` / `value` or a `values` object; removals carry a `removed` array.

```json
{
  "id": "3",
  "method": "events.subscribe",
  "params": {
    "topics": [
      "state",
      "device",
      "vision"
    ]
  }
}
```

```json
{
  "event": "device",
  "data": {
    "phase": "response",
    "device": "robot0",
    "request": "23",
    "response": "Ok"
  }
}
```

Events are live telemetry, not a durable journal or a lossless subscription. Read a fresh snapshot after reconnecting. Position values include `positionAgeMs`; refresh stale coordinates using a device `Position` command. Robot W/U/V are joint angles in degrees; X/Y/Z are millimetres.

## 4. Exchange automation data

Remote writes use the **External.** namespace. This lets programs exchange orders, recipes, inspection results and acknowledgements without overwriting device configuration, calibration, recovery or network policy.

| Method | Parameters | Permission |
| --- | --- | --- |
| `variables.set` | `key`, JSON `value`, optional `persistent` and `revision` | Write |
| `variables.setBatch` | `values` object of External keys, optional `persistent` and `revisions` object | Write |
| `variables.remove` | `key` (External key/subtree), optional `revision` for one key | Write |
| `variables.add` | `key`, numeric `delta` | Write |
| `variables.compareExchange` | `key`, `expected`, `value` | Write |

Values retain their JSON type. Writes are runtime-only by default; set `persistent:true` to include them in workspace storage. `compareExchange` changes an existing value atomically when it matches `expected`; it returns `changed` and the current value. It uses G-Script numeric comparison and value conversion; use numeric or boolean handshake flags. It is a runtime handoff, not an atomic transaction with robot motion. Batch writes update all supplied keys together.

For an edit based on an earlier read, pass the revision string returned by `variables.get`. A changed or deleted key returns `conflict`. A guarded batch takes one revision per key and commits only when every revision matches. Revision `"0"` lets a guarded write create a missing key. Guarded writes preserve the lifetime of existing variables. Set `persistent` when creating a key that should be saved. Clients that omit revisions retain the original direct-write behavior.

Use `variables.add` for an initialized shared numeric counter. It adds the delta under the same lock used by desktop and G-Script writes. The operation preserves the key’s storage lifetime.

```json
{
  "id": "4",
  "method": "variables.setBatch",
  "params": {
    "values": {
      "External.OrderId": "A-1001",
      "External.TargetCount": 24,
      "External.Ready": true
    }
  }
}
```

Use G-Script to read `#External.OrderId`, `#External.TargetCount` and `#External.Ready`. During production, send application data this way rather than competing with a running worker for device control. Save the customer program with the normal desktop workflow before starting production.

## 5. Manage G-Script programs

`programs.validate` accepts a `source` string or an existing `index`. It returns parser/analyzer diagnostics with severity, line, column, code, message and hint. Validation does not run devices and does not replace calibration, homing or runtime acceptance checks.

`programs.create` creates the next worker with `source`, `revision` and optional `name` (up to 64 workers). Its response returns the new `index`.

`programs.set` requires Write access and parameters `index`, `source`, `revision`, optional `name`. It updates an existing worker, clears its old file path, and saves its source to workspace storage. Stop workers and wait for pending device commands before editing. Obtain `revision` from `programs.list` immediately before writing. If another editor changes a program, the request returns `conflict` rather than overwriting it. A `storage_error` means the edit is in memory but was not saved successfully.

```json
{
  "id": "5",
  "method": "programs.set",
  "params": {
    "index": 0,
    "name": "Inspection",
    "revision": "REVISION_FROM_LIST",
    "source": "#External.Result = 1\n"
  }
}
```

`programs.start` requires Full control, `indices` (unique worker indices) and the current `revision`. The normal cell admission checks apply: saved sources, program analysis, calibration, device state, homing and recovery. Its successful response means **start requested**; monitor worker states for execution and completion.

`cell.stop` requests a controlled stop of the whole cell. It is not a hardware emergency stop. `cell.acknowledge` requires `confirmed:true`, meaning the operator has checked the machine, gripper and objects. Required recovery reconciliation must still be completed in the desktop Recovery panel.

## 6. Send device commands

`devices.command` requires Full control:

```json
{
  "id": "6",
  "method": "devices.command",
  "params": {
    "device": "robot0",
    "command": "Position",
    "timeoutMs": 3000
  }
}
```

It accepts one G-code/controller command line, up to 64 KiB, and `timeoutMs` from 100 to 120000 (default 3000). Use IDs returned by `devices.list`: `robot0`, `conveyor0`, `encoder0`, `slider0`, `device0`, etc. Configure and connect devices on the desktop first. The command is routed through the shared command broker, including queue ownership, cell state and configured motion bounds. Remote device commands are blocked while automation owns the cell. The response waits for the controller reply or timeout; the API does not claim a successful pick from `Ok` alone.

For an absolute move, send `G90` and wait for its acknowledgement, then send a `G01 ...` command. Do not pipeline dependent device commands. Use G-Script for coordinated multi-device motion, continuous conveyor tracking and production sequences. If the socket disconnects while a manual command is outstanding, the cell requests a controlled stop; inspect and acknowledge before continuing.

## 7. Object Detector and moving conveyors

`vision.request` passes a supported action to the same vision bridge used by G-Script:

```json
{
  "id": "7",
  "method": "vision.request",
  "params": {
    "action": "visionread",
    "camera": "camera-id",
    "arguments": {}
  }
}
```

Read actions (`visionread`, `visionobject`, `visionwait`, `pocketstatus`) need Read access. Ownership, acquisition, start/stop and configuration actions need Full control.

| Actions | Purpose |
| --- | --- |
| `visionread`, `visionwait`, `visionobject` | Read a fresh snapshot, wait for a new frame, read an object by zero-based `index` |
| `visionstart`, `visionstop` | Request camera acquisition changes; check live readiness afterwards |
| `visionclaim`, `visionpick`, `visionrefresh`, `visioncomplete`, `visionrelease` | Reserve an object, refresh its tracked pose, complete/release a claim |
| `visionconveyor`, `visionqueue`, `visionqueuereset`, `visionrobotframe` | Bind encoder tracking, shared conveyor queues and a robot's calibrated frame |
| `pocketsetup`, `pocketarm`, `pocketframe`, `pocketstatus` | Configure moving output pockets, phase/arm them, bind robot frames |
| `pocketclaim`, `pocketrefresh`, `pocketcomplete`, `pocketrelease`, `pocketclear` | Manage output pocket ownership and planner lifecycle |

Use the camera ID returned by `vision.status`. For pocket actions, the `camera` field contains the planner name. `arguments` uses the same named fields as the corresponding G-Script bridge command. See the [G-Script reference](gscript-runtime.md), [complex automation guide](gscript-complex-automation.md) and [shared-conveyor operator guide](spoon-two-belts-operator-guide.md) for encoder, pick-zone, lease and rigid frame arguments. `visionwait.arguments.timeoutMs` is 1–60000, default 1000.

A simple stationary-object claim uses:

```json
{
  "id": "8",
  "method": "vision.request",
  "params": {
    "action": "visionclaim",
    "camera": "camera-id",
    "arguments": {
      "algorithm": "Blob",
      "classId": -1,
      "leaseMs": 5000
    }
  }
}
```

Check `ok`, then `result.Found` and `result.WorldValid` (bridge flags use numeric 0/1). Retain `result.Token`, refresh with `visionrefresh` using `arguments:{"token":"TOKEN"}`, and finish with `visioncomplete` only after verified placement. Release a claim with `visionrelease` when the object remains untouched. Claims expire after `leaseMs` (100–30000, default 5000); lease expiry/abandonment consumes the identity to avoid an uncertain object being picked twice. A claim grants ownership; it does not move a robot.

Keep the same socket session across read/object or claim/refresh/complete operations: cached snapshots and tokens belong to that session. Bridge replies expose readiness, freshness, calibration target and claim tokens. Missing calibration or stale frames must not be treated as valid robot coordinates. On disconnect, pending waits and ownership bindings are cancelled; abandoned objects are quarantined and must not be blindly picked again. Use normal cell recovery after an interrupted physical cycle.

For custom algorithms on each camera, use authenticated `vision.external.bind/next/begin/submit` on DXS1. Read / Write access is sufficient for detector input; Full control is still needed for robot commands and claims. See [External detectors](external-detector.md). Existing DXV1 Shared source integrations retain their separate correlated vision connection; see [legacy External Vision](external-vision.md).

## 8. Python quick start

The repository includes `script-example/socket-api/deltax_socket.py` (standard library only) and `monitor.py`. Run against Training mode first:

```sh
export DELTAX_SOCKET_KEY='key copied from Socket'
python3 script-example/socket-api/monitor.py --host 127.0.0.1 --port 8844
```

The client reads the greeting, authenticates, assembles partial frames, matches response IDs and queues events. It intentionally does not reconnect or replay control actions automatically.

```python
import os
from deltax_socket import DeltaXSocket

with DeltaXSocket("127.0.0.1", 8844, os.environ["DELTAX_SOCKET_KEY"]) as cell:
    print(cell.call("api.describe"))
    print(cell.call("cell.state"))
    cell.call("variables.set", {"key": "External.Order", "value": "A-1001"})
    state = cell.call("programs.list")
    # Full control and a configured, saved cell are required:
    # cell.call("programs.start", {"indices": [0], "revision": state["revision"]})
```

## Troubleshooting

| Error / symptom | Action |
| --- | --- |
| Connection refused | Open the cell, copy its current address, check LAN selection and firewall |
| `unauthorized` | Copy the current key; restart or Apply invalidates old keys |
| `forbidden` | Select the required desktop access mode and reconnect |
| `conflict` | Refresh programs.list; review changes before writing/starting |
| `busy` / `rejected` | Check worker ownership, pending commands, cell fault and recovery |
| `device_timeout` / connection lost | Read state; inspect physical position and outputs before issuing another motion |
| `vision_error` / `Found:0` / `Ready:0` | Check camera Live state, freshness, calibration, encoder binding and claim filters |
| `stale_id` | Reconcile state; use a new increasing ID for a genuinely new request |
| No variable persistence | Use persistent:true; confirm workspace save health |
