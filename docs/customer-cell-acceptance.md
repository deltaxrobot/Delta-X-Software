# Customer-cell acceptance

Status: **pending physical cell and target-host execution**. No row below is
approved by simulator, unit-test or package-check success alone.

Record the exact package checksum, OS, Qt/runtime manifest, robot firmware,
camera/driver, encoder scale, belt speed, payload/tool, calibration profile and
G-Script version with each run. Keep original logs, production counts and measured
coordinates; record actual duration rather than just "passed".

| Case | Evidence required | Acceptance |
| --- | --- | --- |
| One camera, multiple robots, one belt | Independent check points across each robot's reachable belt region; measured error at agreed line speed | Each robot within the application's agreed pick tolerance; no duplicate claims |
| Tilted camera and tilted robot base | Independent points not used in fitting, across the working plane, with each robot transform | Report maximum/RMS error; wrong/missing calibration blocks production |
| Continuous bread belt, indexed box belt | Encoder/camera timestamps, box sensor transitions, full/empty counts | Box belt stops before placement; full box exits once; no pick from stale position |
| Camera/encoder disconnect | Disconnect/reconnect at idle, waiting, claimed and in-flight stages | Fault is visible; no new stale pick; recovery requires an explicit reviewed action |
| Robot reply lost or delayed | Correlated command and timeout logs | No uncontrolled resend; ownership and Recovery reflect the uncertain operation |
| App/process/power loss | Interrupt before/after claim, grip, placement and durable checkpoint | Restart stays stopped; reconcile held tool/object and counts; never auto-replay motion |
| Long production run | Agreed production-shift duration, target throughput, CPU/RAM and backlog over time | No unbounded memory/backlog growth; missed picks and rejects within agreed limits |
| Driver blocked during close | Vendor fault reproduction and pending-worker message | App retains live resources; retry succeeds on recovery; test separate-process containment if hard-exit guarantee is required |
| Windows, Linux, macOS release | CI report, package manifest and clean-machine startup on each shipped OS/architecture | All mandatory tests and runtime checks pass on the actual target |
| Real vendor camera / YOLO model | Exact vendor plugin/model version and licensed distribution inventory | Required features run; no optional skip for a feature sold to that customer |

Use the existing Simulation cell to rehearse these flows first. Agree numerical
accuracy, throughput and shift-duration thresholds with the customer's process;
do not substitute arbitrary generic values. Keep physical outputs disconnected
until the setup and recovery behavior have been reviewed for that cell.
