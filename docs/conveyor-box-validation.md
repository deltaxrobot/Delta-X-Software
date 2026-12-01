# Conveyor to box workflow

Operate → Examples → **Conveyor → Box** creates an isolated simulation cell with one active robot, a continuous cake conveyor, an indexed box conveyor, one encoder, one proximity input and one camera. Normal device placeholders do not connect to hardware in this cell.

The guide has five steps: Camera, Devices, Box, Calibrate, Run. Defaults are a 2 × 3 pattern, three boxes, 8 mm/s cake travel and 60 mm/s box travel. Gripper D0 supplies simulated grip feedback. Box presence is `Sim.BoxPresent`. The encoder is bound through tracking0. Threshold and pickup region are editable; Detector opens the complete vision workspace. Advanced exposes debounce, settling and exchange timeout.

For a physical cell, open the guided workflow and choose Conveyor → Box. Select real conveyor IDs, the encoder tracking binding, gripper output/feedback and the box input variable. Measure camera-to-robot mapping, encoder scale/direction, image delay, tool/contact heights, the box pattern frame, station I/O and a validation trial. Simulation measurements cannot commission a physical cell.

## Runtime

The generated, saved G-Script uses the normal detector bridge, encoder sampling, broker and checkpoint path. It requires a clear station at job start, starts the cake belt, and runs the box belt until presence is stable. It stops the box belt and waits for settling before claiming any cake. Downstream candidates inside the pickup window take priority. Claims retain the same UID while positions are refreshed from encoder samples during approach. Search retries wait between frames so a gap between cakes does not immediately exhaust all retries.

Each confirmed placement advances one pocket. After the last pocket, the robot has released the cake and retracted before starting the box belt. The input must become stably clear before another box may be accepted. Cycle IDs remain distinct across boxes. At the end of the requested batch both belts stop. During normal filling and exchange, the cake belt runs continuously.

A controlled stop stops both belts and retains a held cake. Loss of box presence is checked before each motion/tool command during filling. Camera/encoder failures prevent stale pickup claims. The simulator independently rejects pickup without a stationary box, release outside an empty pocket, and box movement while the robot is low or holding a cake.

## Simulation and recovery

The scene advances independently of rendering. Moving camera pixels pass through the actual image detector/tracker. Encoder samples travel through the existing calibrated tracking path; simulation is not a prerecorded animation. The model uses discrete Cartesian moves with acknowledgement delay and velocity following. It does not model delta joint dynamics, cake deformation, vacuum physics or actual controller timing.

Fault buttons cover missed grip, offline camera, offline encoder, stuck-high box sensor and missing boxes. Test code also removes a box during filling. Reset scene starts a new batch. An interrupted cycle requires explicit Recover scene confirmation: held virtual material is returned, the station is cleared and the checkpoint reconciliation is recorded. Physical recovery requires inspecting the held part and partially filled box before clearing the station; automatic mid-box continuation is not provided.

The physical station must present empty boxes in a repeatable registered position. A single proximity input does not measure box pose or independently verify empty/full status. Without grip feedback, timed release is recorded as timed evidence, not an independently verified placement. Hardware interlocks and physical timing/throughput validation remain commissioning work.

## Acceptance evidence

`conveyorBoxesUseMovingVisionEncoderAndIndexedSensor` exercises the actual application, guide, calibration, generated G-Script, vision bridge, virtual devices, saving and recovery. It checks three six-pocket boxes, 18 distinct completed object UIDs, continuous cake travel during production, clear-sensor exchange, no grip with missing boxes, encoder/camera loss, retained cake on stop, a stuck sensor after filling, removal during a held pick, and saved guide restoration.

`indexedBoxRecipeValidatesAndPreservesBindings` rejects invalid device/sensor/timing combinations. `movingPickPrefersDownstreamAndSkipsOutsideWindow` checks priority and window filtering. `rejectedEncoderReadCanRecover` checks bounded polling and retry after rejected/lost reads.

Screenshots and execution logs are written under `build/conveyor-box/` and `build/conveyor-box-*.log` during validation. These tests are software evidence; acceptance on the customer's mechanical cell still needs measured stop repeatability, gripper response, image latency and achievable pick rate.

Workspace reopening is checked separately. Encoder calibration context normalizes legacy scalar strings to their declared meaning; the variable store restores saved boolean, numeric and integer-width types in a fresh process. This prevents unchanged calibration records from becoming stale merely because an INI file was reopened. A recovery-required guide opens directly on Run, where Recover scene is available.

## Inclined robot and oblique camera

Devices → **Tilted work plane** selects XYZ camera/encoder calibration. In simulation it enables a plane with robot-space slopes 0.12 in X and 0.08 in Y, and a perspective-warped camera image. The output frame is also inclined. The same 3-box/18-object acceptance run verifies moving XYZ pickup, normal approach/retract, inclined pocket Z, unique claims, saved calibration and program restoration. This is a planar 3D model, not arbitrary-depth vision or joint-orientation inverse kinematics. Physical measurements must use the product contact plane; tool joint angles remain taught separately.
