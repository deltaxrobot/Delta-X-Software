; Object Detector pick & place — moving conveyor
; Camera Coordinates must be calibrated directly in robot0 mm.
; DryRun=1 logs/releases candidates. Set all poses, then Configured=1 and DryRun=0 for motion.
SELECT robot0
#R0DryRun = 1
#R0Configured = 0
#R0SafeZ = 0
#R0PickZ = 0
#R0PlaceX = 0
#R0PlaceY = 0
#R0PlaceZ = 0
#R0TravelFeed = 300
#R0PickFeed = 200
#R0MinConfidence = 0.6
IF #R0DryRun == 0 THEN
 M98 Passert(#R0Configured == 1, "Configure calibrated poses before motion")
 M98 Passert(#R0SafeZ > #R0PickZ)
 M98 Passert(#R0SafeZ > #R0PlaceZ)
ENDIF
M98 PvisionConveyor("camera-a", 0, 0, 1)
M98 PvisionStart("camera-a")
LABEL R0_PICK_LOOP
M98 PvisionWait("camera-a", #R0Vision, 5000)
M98 PvisionPick("camera-a", #R0Pick, robot0, -180, 180, -180, 180, Blob, -1, 30000)
IF #R0Pick.Found == 1 THEN
 IF #R0DryRun == 1 OR #R0Pick.Confidence < #R0MinConfidence THEN
  M98 PlogMessage(#R0Pick.X)
  M98 PlogMessage(#R0Pick.Y)
  M98 PvisionRelease("camera-a", #R0Pick.Token)
 ELSE
  M05
  G01 Z[#R0SafeZ] F[#R0TravelFeed]
  M98 PvisionRefresh("camera-a", #R0Pick.Token, #R0Pick)
  SYNC robot0 ([#R0Pick.VelocityX],[#R0Pick.VelocityY],0)
  G01 X[#R0Pick.X] Y[#R0Pick.Y] Z[#R0SafeZ] F[#R0TravelFeed] SYNC
  M98 PvisionRefresh("camera-a", #R0Pick.Token, #R0Pick)
  SYNC robot0 ([#R0Pick.VelocityX],[#R0Pick.VelocityY],0)
  G01 X[#R0Pick.X] Y[#R0Pick.Y] Z[#R0PickZ] F[#R0PickFeed] SYNC
  M03
  M98 Pdelay(60)
  M98 PvisionComplete("camera-a", #R0Pick.Token)
  G01 Z[#R0SafeZ] F[#R0TravelFeed]
  G01 X[#R0PlaceX] Y[#R0PlaceY] Z[#R0SafeZ] F[#R0TravelFeed]
  G01 Z[#R0PlaceZ] F[#R0PickFeed]
  M05
  M98 Pdelay(60)
  G01 Z[#R0SafeZ] F[#R0TravelFeed]
 ENDIF
ENDIF
M98 Pdelay(100)
JUMP R0_PICK_LOOP
