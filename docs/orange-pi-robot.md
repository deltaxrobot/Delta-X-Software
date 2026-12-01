# Orange Pi robot connection

Orange Pi is a TCP-to-serial transport. Delta X Software uses its normal robot,
G-code, broker, jog and G-Script paths. Commands and actual firmware responses
are forwarded unchanged. There is no separate API control panel.

## Connect from Delta X Software

1. Turn off **Auto scan** for the selected robot and click **Connect**.
2. Select **Orange Pi**, then enter `192.168.50.69:8855`.
3. Send G-code and use the existing robot controls as with COM.

The connection is marked open only after firmware answers `IsDelta` with
`YesDelta`. A listening Orange Pi with a missing robot, occupied connection or
active Pi program does not count as a connected robot. Disconnect uses the
same button. Network loss closes the ordinary robot connection.

The application internally uses `serial+tcp://host:port` to request the identity
check. Ordinary **Socket** connections retain their existing behavior.

## Orange Pi backend

`RobotTcpBridge.py` is enabled explicitly by `DELTAX_ROBOT_TCP_PORT=8855` in the
core service environment. Robot index zero uses 8855, index one uses 8856, etc.
`DELTAX_ROBOT_SERIAL_PORT` can pin a USB path. Otherwise the existing configured
robot path is used; if it is `NONE`/`auto`, exactly one USB serial candidate is
required. Firmware identity is verified by the connecting Mac.

In this mode the robot's serial port is dedicated to the external connection.
The Pi's local robot commands are disabled, including startup homing, resume,
configuration and automatic reconnect. This deliberately gives the serial port
one owner, just as a COM connection does. Existing camera and relay services
continue to run. Pi picking/calibration must be stopped before connecting.

Only one TCP client can use each robot. Serial is opened on connection and
closed on disconnect. Partial commands are discarded on disconnect. There is
no command replay or fabricated `Ok`. Newline-terminated frames are limited to
4096 bytes and queued data to 64 KiB. Firmware errors and fragmented or multiple
response lines are forwarded unchanged.

Use this port on the trusted LAN. The byte stream has the same control access
as a serial cable and has no authentication or encryption. Removing the service
environment override restores the original Pi robot mode after restart; its
original startup behavior may include homing, so do that only intentionally.

## Validation

`device_state` tests native firmware identity, wrong-device rejection, line
framing and disconnect state. Backend `tests/robot_tcp/test_bridge.py` uses only
pseudo-terminals and localhost sockets to test real reply forwarding, exclusive
ownership, inactive serial at startup, partial frames, bounded buffers and
serial loss. Motion commands are tested only against emulators.
