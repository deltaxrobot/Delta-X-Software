# Delta X MCP

MCP-capable AI clients can talk to an open Delta X Software project using the
`delta-x-cli` executable included with the desktop build. MCP uses **stdio**.
The CLI talks to the application through its existing local IPC endpoint under
the same OS account. If several app instances are open, the instance that owns
the CLI endpoint responds.

## Connect a client

1. Use the CLI and desktop from the same build. No project tab needs to be
   selected. Either start the desktop normally, or add `--mcp-launch-app`
   to start the sibling desktop executable when the endpoint is offline at
   client startup. This uses normal startup settings (including any saved
   auto-connections). It is not a separate headless robot runtime.
2. In your AI client's MCP settings, configure a local stdio server with the
   absolute path to `delta-x-cli.exe` and the argument `--mcp`. The JSON below
   shows a Windows configuration.

   ```json
   {
     "mcpServers": {
       "delta-x": {
         "command": "D:/working/source/Delta-X-Software/build/developer-release/delta-x-cli.exe",
         "args": ["--mcp"]
       }
     }
   }
   ```

   Use the installed executable path on your machine. On macOS and Linux the
   executable is named `delta-x-cli`. Client configuration formats may vary.
3. Ask the AI to list open Delta X projects. For an offline syntax check of a
   G-Script program, ask it to call `validate_gscript` with the source. The
   desktop must still be open to run its analyzer.

| Area | Read only | With `--mcp-control` |
| --- | --- | --- |
| Projects and programs | `get_status`, `get_program`, `validate_gscript` | `create_project`, `add_worker`, `edit_program`, `save_program`, `run_gscript`, `stop_gscript` (run ID), `stop_worker` (including desktop-started workers) |
| Devices | `list_ports`, `get_devices`, `get_command_status` | `manage_device` adds/removes/connects/disconnects by ID. `connect_robot` uses the selected robot. `send_device_command` submits a single G/M line through the broker. |
| Vision, tracking and 3D | `get_vision`, `get_vision_frame` (cached image, including age), `get_tracking` | `manage_usb_camera` (Windows identity-verified USB), `set_vision_source`, `open_vision_media`, `set_vision_mode`, `set_scene_pose` (layout only, no robot movement) |
| Variables | `list_variables`, `get_variable` | `set_numeric_variable` requires the previous value and cannot write runtime telemetry. |
| Drawing | `get_drawing_settings`, `generate_drawing_program` (draft only; no execution) | `set_drawing_settings` validates a partial settings update. `import_drawing` replaces paths from SVG, DXF or a raster image. |
| Extensions | `get_reference` lists current G-Script signatures, plugin devices and services | `call_plugin_service` invokes only a method the installed provider advertises. Plugin-specific behavior is the provider's responsibility. |

For a client that should start the app and operate it without clicking the UI,
set `"args": ["--mcp", "--mcp-control", "--mcp-launch-app"]`. A typical
software-only workflow is: `get_status` (or `create_project` if empty),
`add_worker`, `get_program`, `edit_program` with the returned revision,
`save_program` with the new revision and a **new absolute .gcode path**,
`validate_gscript`, then `run_gscript` with the reviewed source. Use
`get_variable` to check its result. You do not have to open the editor.

For a connection use `list_ports`, `manage_device` with an explicit ID,
address and baudrate, then poll `get_devices`. Submission is not confirmation:
after `send_device_command`, poll `get_command_status` with the same project
and commandId. A pending or unknown outcome is **not permission to retry**:
the broker retains bounded recent command IDs; it is not a durable ledger.
For offline vision, select source `media`, open an image with
`open_vision_media`, then use `set_vision_mode` to stop preview. Hardware
tracking needs a live source and a valid calibration.

For a trusted local client that should send control commands, add
`"--mcp-control"` to its argument list and enable the client's operator
approval for hardware-capable calls, especially `run_gscript`,
`send_device_command`, and plugin calls. Script execution passes the same launch checks as a
desktop Run, including project and worker ownership, device state and the
existing Home check. The MCP interface does not expose `--allow-unhomed`,
fault reset, a shell, or a generic UI click operation.

Script execution waits for the outcome with a default 120-second limit.
Set `--mcp-run-timeout 600` for 10 minutes or `--mcp-run-timeout 0` to
remove this server-side script deadline (clients may have their own). If the
MCP client cancels the call, closes the session or exceeds the limit, closing
the IPC socket requests the application's software Stop for the accepted run.
Check status and the physical cell before retrying an uncertain run. There is
no automatic replay. Stop acknowledgements mean the stop request was submitted.
The [CLI reference](cli.md) describes runtime launch checks and stopping.

There is no promise of one tool per desktop button. In particular, first-time
phone pairing, OS camera permissions, interactive calibration wizards, the
drawing/Blockly editors and third-party UI panels without a service contract
do not have full MCP equivalents. Do not use variable writes as a substitute
for device configuration or calibration. This is a local desktop host, not
an unattended safety controller.

## How tool discovery stays current

The running desktop publishes tool names, descriptions, argument schemas and
access modes from `include/McpCatalog.h`. The MCP transport fetches the catalog
on `tools/list` and checks it every three seconds. When tool definitions change,
it sends `notifications/tools/list_changed` to connected clients. Clients that
cache tools without handling that notification may need a manual refresh.
When the app is closed, the available tool list is empty. It repopulates after
the updated desktop opens.

Changes to an existing tool's implementation take effect when you build and
restart the desktop. For a new AI operation, register its schema and route in
the desktop catalog and implement the matching desktop IPC operation. The MCP
transport uses the new contract without another tools list to maintain. New
buttons and internal features require this registration to become AI tools.
`delta-x-cli --build-info` reports the compiled CLI identity when diagnosing
matching installs.

This local setup is for AI clients that can launch stdio MCP servers on the
machine that runs Delta X. A cloud-only AI client needs a separately configured
deployment with authentication and transport appropriate to its environment.
See the [MCP stdio specification](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports)
and [tool change notification](https://modelcontextprotocol.io/specification/2025-11-25/server/tools).

## Verify

```sh
python tools/run-tests.py --test cli_transport --test cli_integration --test control_plane
```

The integration tests launch a real stdio process against a temporary desktop
project, exercise discovery and tool refresh, and run a software-only G-Script
program with control enabled.
