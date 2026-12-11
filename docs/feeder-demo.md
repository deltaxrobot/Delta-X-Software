# Tablet Feeder

The tablet demo uses on-screen ICs and connectors to test whether the browser
registers contact with exposed parts. It runs in the tablet browser
after the page loads. The pick count belongs to the current browser tab.

1. Connect the computer and tablet to the same private Wi-Fi network.
2. In Delta X Software, select your project and click **Phone control** in the status bar at the bottom right, then click **Pair phone**.
3. Scan the QR code with the tablet or open the copied link in its browser. Select **Tablet feeder** on the tablet.
4. Under **Parts**, select **IC**, **Connector**, or **Mixed**, then tap **Add parts**.
   Each pour drops up to five parts into the existing tray, with space for up
   to 25 parts. Use **Empty tray** before starting with a different mix.
5. Choose **Soft**, **Normal**, or **Strong**, then tap **Shake** for a
   half-second burst at 50 Hz. Use
   **Angle view** to see parts bounce, flip, and land on one another. Use
   **Top view** for the overhead camera framing. Tap **Stop** to bring the drive
   down early, or wait for the burst to end.
6. Once the tray settles, tap any exposed part. **Picked**
   increases and the part disappears. Let the remaining pile settle before the
   next pick. Where parts overlap, contact is scored against the first surface
   along the viewing ray.
7. Tap an empty area of the tray to test a miss. **Missed** increases.

Switch to **Robot control** and back in the same tab to keep your tray and scores. Tap **Resume** to continue a paused round.

On a landscape phone the tray fills the available height. **Add parts** and **Shake** stay on the edge. Open **Controls** for part type, vibration strength, view, pause, scores, or to return to Robot control. Tap **Done** to close.

**Tray only** expands the workspace and hides the part and vibration controls. Tap it again to return.

**Pause** freezes the round. **Resume** continues it from the same positions and
velocities. Both adding parts and emptying the tray preserve the session scores.
Change orientation before starting a round. If the tablet
rotates while the tray is moving, or the page goes into the background during a round, use
**Resume** to continue.

The feeder records successful picks from browser touch events. Camera
calibration, G-Script integration, and placement are future stages.

The physics uses 3D rigid bodies with gravity, thickness, and material-specific
contact properties. A clear cover contains parts during strong shakes without
blocking the camera view. The motion presets are tuned for demonstration.
Matching a physical feeder requires measured tray motion and material data.
