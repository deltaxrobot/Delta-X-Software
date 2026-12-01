; Dry pick protocol: no robot movement or outputs. Camera must map directly to robot0.
; Change camera-a to the Object Detector camera ID. Enable tracking and a detector.
M98 PvisionConveyor("camera-a", -1, 0, 1)
M98 PvisionStart("camera-a")
M98 PvisionWait("camera-a", #DryVision, 5000)
M98 PvisionPick("camera-a", #DryPick, robot0, -180, 180, -180, 180, Blob, -1, 5000)
IF #DryPick.Found == 1 THEN
 M98 PvisionRefresh("camera-a", #DryPick.Token, #DryPick)
 M98 PlogMessage(#DryPick.X)
 M98 PlogMessage(#DryPick.Y)
 M98 PvisionRelease("camera-a", #DryPick.Token)
ENDIF
