# Workflow Composer

Open **Program → Create → Workflow Composer…** to combine control steps with calibrated robot operations. Each worker generates a G-Script program. **Create programs** saves programs without running devices.

## Start with an existing operation

1. In **Automation setup**, choose a template and configure pickup, output, camera, tracking, tool and calibration.
2. Select **Compose…** to add the recipe to Operations and create its workers. Add branches, loops, I/O and procedures as needed.
3. Select a worker on the left and a step in the tree. Edit its fields on the right. Select **Yes / No**, **Ready / Timeout** or **Body** before `+` to add to that branch. ↑/↓ reorder siblings; Duplicate copies the subtree.
4. Keep **Logic preview** enabled. Choose preview outcomes in Wait/Read detector, create programs and run them in Program to check each branch.
5. Reopen the workflow from the top list, complete calibration for all used operations, disable Logic preview and regenerate. Select only Production workers for production.

Start blank or Open the [inspection station example](examples/inspection-station.workflow.json) to try Wait → Read detector → Branch → Call with a Controller worker. Imports always enable Logic preview. `+` under Operations opens **Operation Setup**; **Use operation** adds it to the workflow without creating a standalone program. Call it using Robot operation. Path process has **Activate tool**; disable it for positioning along a taught path.

## Steps

| Step | Purpose |
|---|---|
| Robot operation | Run calibrated pickup, placement, vision, tracking or path processing. Action selects a robot worker or the operation's Prepare/Shutdown action. |
| Set variable | Set a cell variable, e.g. `Batch.Count` to `#Batch.Count + 1`. |
| Branch | Choose Yes/No from an expression, e.g. `#Inspection.Count > 0`. |
| Repeat / Break | Repeat a bounded count/expression. Maximum caps unexpected counts. Break exits the nearest Repeat. |
| Wait for signal | Poll a condition until Ready or Timeout. Each branch can contain steps; an empty Timeout branch faults and stops. |
| Delay | Wait a bounded duration. |
| Device output | Send one I/O command with a timeout. Robot accepts M03/M05/M6 Dn; motion belongs in calibrated operations. Conveyor uses `M311 speed`; other devices use their configured protocol. |
| Read detector | Wait for a fresh result from an enabled camera. Result `Inspection` exposes `.Ready`, `.Pass`, `.Count`, `.TrackCount`. This step does not claim or move parts; vision operations do that. |
| Exclusive resource | Hold a named resource throughout Body. Workers must use the same name to protect a shared station or counter. |
| Call procedure | Run a reusable sequence. Add with + Procedure; editing Name updates Call references. Recursion is rejected. |
| Require | Stop with Message if the condition is false. |
| Log | Record a message in the operational log. |

Wait reads actual sensor variables updated by the driver. Check names and values in Variables first; naming a variable does not create a sensor. Read detector uses a **camera ID**, not its display name. One camera can serve multiple robots through shared-conveyor operations and shared claims.

## Example: inspect, pick and change trays

- Add vision operation `operation1`, with camera, pickup bounds, placement and tool. Use one cycle per call to inspect between picks.
- Add procedure `placeOne`: Read detector → Branch `#Inspection.Count > 0` → Yes: Robot operation; No: Log or Wait/Delay.
- Production worker: Set `Batch.Count = 0` → Repeat `10` → Body: Wait for station permission → Ready: Call `placeOne`; Timeout: Require `0` with an actionable message.
- Pack-to-grid destination indices persist across operation calls in the **same worker and run**. Exceeding capacity faults rather than overwriting a full pocket. Start a new run only after a replacement tray is ready. Batch/container operations retain their own recipe handshakes.
- Choose **Robot = Controller** for I/O/inspection without robot motion. Each robot Production worker must own a different robot; combine operations on the same robot in one worker.

For two belts/two robots, open the [spoon recipe](spoon-two-belts-operator-guide.md), then Compose. **Prepare cell** combines box-phase registration and belt startup; two Production workers share pickup claims; **Stop belts** runs separately after the robots stop. A continuous tracking operation returns only on completion/stop. Use finite operation cycles to insert logic between parts.

## Save and update

The top list stores multiple workflows in the cell. New/Open preserve the previous draft. Switching, importing or reopening always enables Logic preview. Close retains the draft. Save exports operations and workflow to `.workflow.json`; saving/exporting the cell includes the draft and library. Calibration remains tied to that cell's devices and geometry.

Create programs updates the same worker/name when the previous generated source retains its seal. Manual or edited programs are preserved. Review the program list to avoid running both versions. Removing/renaming a worker does not delete its old program. Change generated logic in Composer and regenerate to preserve calibration bindings.

## Preview and Stop

Logic preview sends no motion, I/O, detector requests or resource locks. It skips Delay and caps each Repeat at 20 iterations. Chosen ready/pass/count values test logic; they do not simulate camera pixels or mechanics. Use Cell Simulation and physical acceptance tests for geometry and timing.

Wait can branch on timeout. Camera loss, stale results, driver/motion/claim failures or a false Require follow Stop/Recovery. A valid frame with no parts returns Count = 0. Faults do not automatically release held parts or replay an interrupted operation.

Device output has **Retain on Stop**. A gripper may need to retain a part; auxiliary drives require the correct Stop command/channel. The compiler rejects conflicting Stop policies on one robot/conveyor output and auxiliary shutdown on an operation's gripper channel. Stop sends registered drive commands; physical stopping depends on the device/driver. Resource locks do not calculate collision clearance. Acquire multiple locks in the same order in every worker.

Limits: 32 workers, 64 operations, 64 procedures, 2048 steps, nesting/call depth 16, 2 MB documents. Execution Limit counts Composer steps/iterations; internal operation loops retain recipe/runtime timeout and Stop rules. A procedure cannot Break out of its caller's loop, and Break cannot bypass Resource unlock.

Composer coordinates existing runtime capabilities. New recognition algorithms, kinematics or unsupported devices require the corresponding module/driver. Manual G-Script supports advanced logic outside the palette; it does not automatically become a calibrated operation.
