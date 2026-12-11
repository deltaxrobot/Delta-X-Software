# G-Script command desk reference

For the exact parameter order, open [Command signatures](command-signatures.md).
Names in square brackets there are optional. In an actual motion line,
brackets such as `X[#Target.X]` instead mean **evaluate this expression**.
One statement goes on each line; a semicolon starts a comment outside quotes.

## Statements, expressions and data

| Form | Use | Example file |
| --- | --- | --- |
| `#name = expression`, `#group.field` | Read or write project variables; initialize before arithmetic. Quote text. | [Language](../script-example/gscript-command-tour/00-language.gcode) |
| `IF / ELIF / ELSE / ENDIF`, `IF condition THEN statement` | Choose a branch or execute one inline statement. | [Language](../script-example/gscript-command-tour/00-language.gcode) |
| `FOR … TO … STEP … / ENDFOR`, `FOR EACH … IN …`, `WHILE / ENDWHILE` | Count, iterate a list, or repeat while true. BREAK exits the loop; CONTINUE skips to its next pass. | [Language](../script-example/gscript-command-tour/00-language.gcode) |
| `SWITCH / CASE / DEFAULT / ENDSWITCH` | Select one branch without fall-through. | [Language](../script-example/gscript-command-tour/00-language.gcode) |
| `FUNCTION / LOCAL / RETURN / ENDFUNCTION` | Give a routine arguments and local scratch values. Use `#Result = #FunctionName(args)` for its return value. | [Functions](gscript-runtime.md) |
| `LABEL / JUMP`, `N / GOTO`, `O / M98 / M99` | Labels, numbered lines, and legacy subprograms. Do not jump into another block. | [Language](../script-example/gscript-command-tour/00-language.gcode) |
| `+ - * / % ^`; comparisons, AND, OR, XOR | Numeric expressions and conditions. Division by zero faults. | [Language](../script-example/gscript-command-tour/00-language.gcode) |
| `#sin`, `#cos`, `#tan`, `#atan`, `#atan2`, `#sqrt`, `#abs`, `#round`, `#floor`, `#ceil`, `#min`, `#max`, `#pow`, `#log`, `#log10`, `#exp` | Numeric functions. Trigonometric angles use degrees; e.g. `#Value = #sin(90)` gives 1. | [All math examples](../script-example/gscript-command-tour/01-math.gcode) |
| `#Point = (x,y,z)`, `.X`, `.Y`, `.Z`, `#T.Map(x,y)` | Build a point, access its components, or map XY. Map does not compute a safe robot height. | [Points](../script-example/gscript-command-tour/03-points-and-map.gcode) |
| `SELECT robot0`, `robot0 G01 …`, `MOVE #Point F…`, `MOVETO #Point F…` | Select a destination, address a device explicitly, or expand a robot-frame XYZ point into a linear move. These moves operate hardware. | [Routing](../script-example/gscript-command-tour/10-device-routing.gcode) |
| `SYNC robot0 (vx,vy,vz)`, `syncDelay` | Configure synchronized travel and perform a moving dwell; not the same as an idle delay. | [Runtime guide](gscript-runtime.md) |

## Built-in calls: what changes?

| Calls | Inputs, outputs and effects |
| --- | --- |
| `assert`, `logMessage`, `delay`, `waitUntil` | Assert a condition (false stops the worker and reports the line), log a message, wait a duration, or poll a condition with a timeout. Times are milliseconds. Example: `waitUntil(#PartReady == 1, 1000, 20, "Part timeout")`. |
| `send`, `sendGcode` | Send a command to a named device. Optional output variable receives the reply. For a connected robot that supports the position query: `send(robot0, "Position", #Reply, 1000)`. A query is not a move. |
| `pauseCamera`, `captureCamera`, `resumeCamera` | Pause acquisition, request a frame or resume acquisition; require a configured camera. |
| `detect`, `readDetection` | Run a detector profile into a named list; read a zero-based result into a named item. See [detection list variables](detector-tools.md). |
| `captureAndDetect`, `updateTracking` | Capture detections for a tracking instance or refresh its tracked positions. Verify camera mapping, encoder direction and tracking freshness first. |
| `objectsInArea`, `claimObject` | Inspect available objects within XY bounds or reserve one for an owner. Inspect the result's Count or Found before using coordinates. An area query is not a reservation. |
| `setObjectOffset`, `releaseObject`, `completeObject`, `removeObject` | Modify or release an owned claim, mark a confirmed pickup complete, or remove the claimed object. Pass the same tracking ID, UID and owner. Never complete on an unconfirmed pickup. |
| `addObject`, `clearObjects`, `deleteFirstObject`, `deleteObject` | Legacy list mutations; clearing/deleting changes data. Explore [object primitives](../script-example/gscript-command-tour/12-object-primitives.gcode) only in an isolated project with the required harness. |
| `syncDelay`, `syncConveyor`, `stopSyncConveyor` | A synchronized dwell can move the robot. The last two calls are legacy compatibility flags, not tracking compensation. |

## Specialized calls and extensions

Cloud-point expressions use the active interpolation profile, not a saved
planar matrix. The [cloud mapping example](../script-example/gscript-command-tour/02-cloud-mapping.gcode)
shows calibration CRUD, interpolation methods, X/Y/Z results, confidence,
validation and import/export. It modifies mapping data; do not run it on
a production profile. The [legacy area query](../script-example/gscript-command-tour/14-legacy-area-query.gcode)
reads candidates but does not prevent a second worker taking them.

For installed plugins, the [signature list](command-signatures.md) shows the
provider's own contract. Installing a plugin can add commands; the same script
may therefore require that plugin on another machine. See the [plugin guide](plugin-system.md).
