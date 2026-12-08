# Web Control and Control API v1

## Use a phone

1. Open a project in Delta X Software, connect the robot locally, and verify
   that the work area is clear and the cell is in **Ready**.
2. Select your project, then click **Phone control** in the status bar at the
   bottom right, next to the project socket address. This opens the
   **Phone control** dialog for the selected project.
   If the PC has more than one adapter, choose the network your phone uses.
   Click **Pair phone** to start phone access and show a QR. Opening the dialog
   or selecting an adapter does not start access. Change the socket address
   under **Project Settings → Network**. Phone pairing does not change that
   listener.
3. On the same private machine network, scan the QR and open
   the link on the phone. Select **Robot control** to jog or **Tablet feeder**
   to practice picks. You can switch at the top of either workspace. **Copy link** works the same
   way, including on builds without QR encoding. Confirm which robot is
   selected before moving it. Use **Pair phone** again on the desktop if the QR
   expired or was already scanned. Use **Tools → Disconnect** on the phone to end
   its session. **Turn off access** on the desktop closes phone
   access and disconnects all paired phones for this project.
4. While phone access is on, the status bar button turns green and reads
   **Phone access on**, with the number of paired devices. If another project
   has phone access on, the button names that project. The dialog lists each
   paired device with its type, address and pairing time. **Disconnect** next
   to a device ends only that device's session; it must scan a new QR to
   control the robot again.
5. **Open on this computer** opens Web Control in a browser on the PC itself.
   It does not need phone access.

| Control | Behavior |
| --- | --- |
| **Home robot** | Starts homing the selected robot with one tap, without a confirmation dialog. The result appears next to the button. Clear the work area first; Home moves the robot. |
| **Step** | Tap an axis for one move at the selected step size. While it finishes, the latest tap can request one more step. The status shows its direction (for example, **Next X+**). It expires after 250 ms or when you leave the pad. |
| **Hold · 1 mm** | Makes successive 1 mm moves on X, Y or Z while held. The selected Step size is preserved. |
| **Release** | Stops dispatching additional increments. A controller command already issued may finish before Step is available. |

The XY pad follows robot coordinates. Right is X+, up is Y+, and the separate vertical control moves Z. The center shows the linear jog increment in millimeters. Choose **Joint axes** to jog the configured W/U/V joints in degrees. Returning to **Linear axes** restores the XYZ pad. **Tools** contains Home, motion settings, I/O, device commands, and Disconnect.

**Step** is the default mode. Switch to **Hold** to show the six 1 mm
direction buttons, then back to **Step** to use the previous step size.
The page sends a stop on release, finger leaving the button, cancellation,
loss of focus, or page exit. The desktop also stops dispatching if no fresh
hold heartbeat arrives for 450 ms, or after 30 seconds of a single hold. The
app keeps at most one increment in flight. Network delay, firmware motion
and physical stopping time are separate; this is **not** a safety-rated stop.
Keep the hardware emergency stop accessible.

Before pairing a phone, the desktop Web Control server only listens on loopback.
Phone access listens on the selected private IPv4 interface and stays
available after the QR dialog closes, until you turn it off or close the project.
LAN mode uses plain HTTP:
**do not port-forward it, put it on public/shared Wi-Fi, or expose it to the
Internet**. The QR or its pairing link grants control to the first device
to redeem it, so keep it private. It expires after 2 minutes and works once;
the resulting session expires after 30 minutes or when phone access ends.
If your phone cannot reach the page, check that both devices are on the same
private network and that the network allows devices to communicate.

## Integrate another application

Use **Copy link** from the project's **Phone control** dialog.
The actual port is shown in the dialog (usually 5000; another project may
use a different port). The API does not depend on selected Qt widgets or
the desktop robot selection.

- Read the `pair` fragment from a newly issued link. Send
  `POST /api/v1/pair` with `{"code":"<pair fragment value>"}` and
  `Content-Type: application/json`. Keep the response session cookie in
  your client's cookie jar. This replaces the former shared bearer-key flow.
- Send `POST /api/v1/control` with `Content-Type: application/json` and the
  session cookie. Use the exact host and port in the pairing link. On exit,
  send `POST /api/v1/session/end` with body `{}` to revoke your session.
- Successful service responses have `{"version":1,"ok":true,"result":{...}}`;
  service rejections have `ok:false` and `error.code` / `error.message`.
  Check both the HTTP status and `ok`. HTTP 200 alone does not mean a device
  ran or accepted a command.
- Supply a unique `id` (12–80 ASCII letters, digits, underscores or hyphens)
  for `jog.step` and `device.command`. Accepted requests return `commandId`.
  Echoed IDs correlate requests; recent IDs are deduplicated within the
  running project, not across restarts. Never retry a move automatically
  after an unknown outcome; query its existing command ID first. At most 128
  recent jobs are retained, with completed entries evicted before pending ones.
- Use a device ID advertised by `status`, for example `robot0`. The API
  rejects disconnected devices and commands that conflict with desktop or
  automated control. A connected state is not a claim that motion is safe.

| `op` | Other fields | Result |
| --- | --- | --- |
| `status` | — | Cell state; devices with connection state, configured robot step and rotary axes; jog reservation and timing limits. |
| `step.set` | `device`, `mm` | Updated robot preset: 0.1, 0.5, 1, 5, 10, 50 or 100. |
| `jog.step` | `id`, `device`, `direction` e.g. `X-`. Optional `expectedStep` and `waitForCompletion`. | `commandId` and step used. X/Y/Z plus configured rotary axes. A changed preset returns `step_changed` when `expectedStep` is supplied. With `waitForCompletion: true`, the HTTP reply includes the job state and detail. After about 600 ms a long move returns `pending`. Follow it with `command.status` using the same ID. |
| `jog.prepare` | `device`, `direction` | A short-lived `lease`. No movement is issued here. XYZ only. |
| `jog.pulse` | `lease` | Starts or renews 1 mm Hold. Send about every 100 ms, only while the operator is holding. Do not resume an expired lease. |
| `jog.stop` | `lease` | `stopped` or `draining`; safe to repeat for the same lease. |
| `device.command` | `id`, `device`, `command` | One uppercase G/M command, at most 79 characters, with space-separated numeric arguments. Returns `commandId`; query it for the device reply. |
| `command.status` | `commandId` | `pending`, `completed`, or `failed`, plus the reply or failure detail. |

Read-only example using Python's standard library. Supply a new, unscanned
link from the dialog via `DELTA_CONTROL_PAIR_URL` in your integration's
environment. Do not log or hardcode the link, pairing code, or session cookie.

```python
import json
import os
from http.cookiejar import CookieJar
from urllib.parse import parse_qs, urlsplit, urlunsplit
from urllib.request import HTTPCookieProcessor, Request, build_opener

link = urlsplit(os.environ["DELTA_CONTROL_PAIR_URL"])
base = urlunsplit((link.scheme, link.netloc, "", "", ""))
pair_code = parse_qs(link.fragment)["pair"][0]
client = build_opener(HTTPCookieProcessor(CookieJar()))

def post(path, body):
    request = Request(
        base + "/api/v1/" + path,
        data=json.dumps(body).encode(),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with client.open(request, timeout=3) as response:
        payload = json.load(response)
    if not payload["ok"]:
        raise RuntimeError(payload["error"]["message"])
    return payload["result"]

post("pair", {"code": pair_code})
try:
    print(json.dumps(post("control", {"op": "status"}), indent=2))
finally:
    post("session/end", {})
```

Use the [local CLI](cli.md) to run an entire G-Script file; use the
[external vision protocol](external-vision.md) for detector frames and
results. API v1 does not execute G-Script text, modify arbitrary variables,
or expose widget names. The unauthenticated form-style Web Control POST
endpoint is no longer available. The separate, default-disabled legacy TCP
control is not required for Web Control.
