; Shared conveyor setup reference. Replace example numbers with measured calibration.
; No motion. Run reset only after stopping workers and clearing the ENTIRE conveyor,
; including sections outside the image. Empty camera alone cannot prove an empty belt.
M98 PvisionStart(shared-camera)
M98 PvisionWait(shared-camera, #Frame, 5000)
M98 PvisionQueueReset(shared-camera)
M98 PvisionConveyor(shared-camera, 0, 0, 1, 0, 0)
M98 PvisionRobotFrame(shared-camera, robot0, 0, 0, -250, 1, 0, 0, 0, 1, 0, 0, 0, 1)
M98 PvisionQueue(shared-camera, 2000, 120000, 3)
; Optional fixed-W approach profile. Binding a route alone sends no motion.
M98 PvisionRoute(shared-camera, robot0, 10, 170, 100, 45, 0, 0, 0, 1)
M98 PvisionRead(shared-camera, #Shared)
M98 PlogMessage(#Shared.QueueCount)
; Each worker binds its own robot frame and uses visionPick / visionRefresh.
; Automation Setup generates these bindings and complete pick/place programs.
