; Use the saved upstream camera setup. The continuous demo waits for the next part.
SELECT robot0
M98 PvisionStart("camera0")
M98 PvisionProfile("camera0", robot0, #Job)
IF #Job.RunMotion == 1 THEN
 M98 PresourceLock("robot0.gripper", 2000)
 IF #Job.DemoBelt == 1 THEN
  M98 Psend(conveyor0, "M311 35", #Reply, 1000)
 ENDIF
 IF #Job.HasFeedback == 1 THEN
  M98 PwaitSignal(#Job.Feedback, 0, #Job.TimeoutMs)
 ENDIF
 G90
 M98 Psend(robot0, "Position", #Reply, 2000)
 G01 Z[#Job.SafeZ] F[#Job.TravelFeed]
ENDIF
#PickCycle = 0
WHILE 1 == 1
 #Part.Found = 0
 FOR #Search = 1 TO #Job.SearchFrames
  IF #Job.Continuous == 1 THEN
   IF #Demo.StopAfterPick == 1 THEN
    BREAK
   ENDIF
  ENDIF
  M98 PvisionWait("camera0", #Frame, #Job.TimeoutMs)
  M98 PvisionPick("camera0", #Part, robot0, #Job.MinX, #Job.MaxX, #Job.MinY, #Job.MaxY, #Job.Algorithm, #Job.Class, 6000)
  IF #Part.Found == 1 THEN
   IF #Part.Confidence >= #Job.Confidence THEN
    BREAK
   ENDIF
   M98 PvisionRelease("camera0", #Part.Token)
   #Part.Found = 0
   #Part.Reason = "Detection confidence below threshold"
  ENDIF
 ENDFOR
 IF #Job.Continuous == 1 THEN
  IF #Part.Found == 0 THEN
   IF #Demo.StopAfterPick == 1 THEN
    BREAK
   ENDIF
   CONTINUE
  ENDIF
 ENDIF
 #PickCycle = #PickCycle + 1
 M98 Passert(#Part.Found == 1, #Part.Reason)
 IF #Job.RunMotion == 0 THEN
  M98 PlogMessage(#Part.ContactMs)
  M98 PlogMessage(#Part.ExtrapolatedMm)
  M98 PvisionRelease("camera0", #Part.Token)
 ELSE
  M98 Pcheckpoint("approaching", #PickCycle, #Part.UID, robot0, 0, #Job.Evidence)
  M98 PvisionMove("camera0", #Part.Token, approach)
  M98 PvisionMove("camera0", #Part.Token, contact)
  M98 Pcheckpoint("gripping", #PickCycle, #Part.UID, robot0, 0, #Job.Evidence)
  M98 Psend(robot0, #Job.On, #Reply, 2000)
  IF #Job.HasFeedback == 1 THEN
   M98 PwaitSignal(#Job.Feedback, 1, #Job.TimeoutMs)
  ELSE
   M98 Pdelay(#Job.SettleMs)
  ENDIF
  M98 Pcheckpoint("gripped", #PickCycle, #Part.UID, robot0, 0, #Job.Evidence)
  M98 PvisionComplete("camera0", #Part.Token)
  G01 Z[#Job.SafeZ] F[#Job.TravelFeed]
  M98 Pcheckpoint("placing", #PickCycle, #Part.UID, robot0, 0, #Job.Evidence)
  IF #Job.Rotate == 1 THEN
   G01 X[#Job.PlaceX] Y[#Job.PlaceY] W[#Job.PlaceW] F[#Job.TravelFeed]
  ELSE
   G01 X[#Job.PlaceX] Y[#Job.PlaceY] F[#Job.TravelFeed]
  ENDIF
  G01 Z[#Job.PlaceZ] F[#Job.ContactFeed]
  M98 Psend(robot0, #Job.Off, #Reply, 2000)
  IF #Job.HasFeedback == 1 THEN
   M98 PwaitSignal(#Job.Feedback, 0, #Job.TimeoutMs)
  ELSE
   M98 Pdelay(#Job.SettleMs)
  ENDIF
  M98 Pcheckpoint("released", #PickCycle, #Part.UID, robot0, 0, #Job.Evidence)
  G01 Z[#Job.SafeZ] F[#Job.TravelFeed]
  M98 Pcheckpoint("placed", #PickCycle, #Part.UID, robot0, 0, #Job.Evidence)
 ENDIF
 IF #Job.Continuous == 0 THEN
  BREAK
 ENDIF
ENDWHILE
IF #Job.RunMotion == 1 THEN
 M98 PresourceUnlock("robot0.gripper")
ENDIF
