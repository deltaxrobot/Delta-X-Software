; Current G-Script | one moving part per Run, one robot, belt started separately.
; Run delta-x2-compact-setup.gcode first. Use tracking0 / MovingParts.
; 0 = preview only, 1 = raised approach, 2 = timed pick and place.
#CP.Mode = 0
#CP.Result = "SEARCHING"
#CP.UID = -1
M98 Passert(#CP.ProfileLoaded == 1, "Run the compact setup script first")
M98 Passert(#CP.Mode == 0 OR #CP.Mode == 1 OR #CP.Mode == 2, "Invalid mode")
M98 Passert(#CP.MaxFrameAgeMs > 0 AND #CP.MaxFrameAgeMs <= 1000, "Invalid frame age limit")
IF #CP.Mode > 0
    M98 Passert(#CP.HoverVerified == 1 AND #CP.TravelF > 0 AND #CP.HoverLeadMs > 0, "Verify hover geometry, feed and lead time")
    M98 Passert(#CP.XMin < #CP.XMax AND #CP.YMin < #CP.YMax AND #CP.MinZ < #CP.ClearZ, "Invalid pick window")
    M98 Passert(#CP.Vx != 0 OR #CP.Vy != 0, "Enter the measured belt velocity")
ENDIF
IF #CP.Mode == 2
    M98 Passert(#CP.GripVerified == 1 AND #CP.PickF > 0 AND #CP.ContactLeadMs > 0, "Verify the stationary pickup and contact timing")
    M98 Passert(#CP.DropZ >= #CP.MinZ AND #CP.DropZ < #CP.ClearZ, "Invalid drop height")
    M98 Passert(#CP.VacuumOn != "" AND #CP.VacuumOff != "" AND #CP.GripMs > 0 AND #CP.ReleaseMs > 0, "Set the verified vacuum commands and timings")
    M98 Passert(#CP.ContactToClearMs > #CP.GripMs AND #CP.MaxSlipMm > 0, "Set the measured slip budget")
    #CP.Vz = #CP.ZA * #CP.Vx + #CP.ZB * #CP.Vy
    #CP.Slip = #sqrt(#CP.Vx * #CP.Vx + #CP.Vy * #CP.Vy + #CP.Vz * #CP.Vz) * #CP.ContactToClearMs / 1000
    M98 Passert(#CP.Slip <= #CP.MaxSlipMm, "Measured belt speed exceeds the timed-pick slip budget")
ENDIF

M98 PpauseCamera
#CP.Lead = #CP.HoverLeadMs
IF #CP.Mode == 0 AND #CP.ContactLeadMs > 0 THEN #CP.Lead = #CP.ContactLeadMs
FOR #CP.Frame = 1 TO 12
    #CP.Found = #ReadTarget(#CP.Lead)
    IF #CP.Found == 1 THEN BREAK
    M98 Pdelay(40)
ENDFOR

IF #CP.Found == 0
    #CP.Result = "NO_TARGET"
ENDIF
IF #CP.Found == 1 AND #CP.Mode == 0
    #CP.Result = "PREVIEW_ONLY"
    M98 PlogMessage("Inspect CP.X, CP.Y, CP.Z and CP.Lead in Variables")
ENDIF
IF #CP.Found == 1 AND #CP.Mode > 0
    robot0 G90
    robot0 G01 X[#CP.X] Y[#CP.Y] Z[#CP.ClearZ] F[#CP.TravelF]
    #CP.Result = "HOVER_COMPLETE"
    IF #CP.Mode == 2
        #CP.Found = #ReadTarget(#CP.ContactLeadMs)
        M98 Passert(#CP.Found == 1, "Target lost or outside the pick window; no descent")
        robot0 G01 X[#CP.X] Y[#CP.Y] Z[#CP.Z] F[#CP.PickF]
        M98 Psend(robot0, #CP.VacuumOn)
        M98 Pdelay(#CP.GripMs)
        robot0 G01 Z[#CP.ClearZ] F[#CP.PickF]
        robot0 G01 X[#CP.DropX] Y[#CP.DropY] Z[#CP.ClearZ] F[#CP.TravelF]
        robot0 G01 Z[#CP.DropZ] F[#CP.PickF]
        M98 Psend(robot0, #CP.VacuumOff)
        M98 Pdelay(#CP.ReleaseMs)
        robot0 G01 Z[#CP.ClearZ] F[#CP.PickF]
        #CP.Result = "TIMED_CYCLE_UNVERIFIED"
    ENDIF
ENDIF

FUNCTION ReadTarget(leadMs)
    LOCAL #before = #Tracking.0.LastCommittedFrameId
    M98 PcaptureAndDetect(0)
    M98 PwaitUntil(#Tracking.0.LastCommittedFrameId > #before, 500, 10, "New tracking snapshot missing")
    IF #Tracking.0.State != "READY" OR #MovingParts.Count != 1 THEN RETURN 0
    IF #MovingParts.0.State != "CONFIRMED" THEN RETURN 0
    IF #Tracking.0.LastCommitLatencyMs + #Tracking.0.VisionAgeMs > #CP.MaxFrameAgeMs THEN RETURN 0
    IF #CP.UID >= 0 AND #CP.UID != #MovingParts.0.UID THEN RETURN 0
    ; Tracking already compensates motion up to the snapshot using Virtual Encoder.
    ; Add only the measured time from the snapshot to the next robot endpoint.
    #CP.X = #MovingParts.0.X + #CP.Vx * #leadMs / 1000
    #CP.Y = #MovingParts.0.Y + #CP.Vy * #leadMs / 1000
    #CP.Z = #CP.ZC + #CP.ZA * #CP.X + #CP.ZB * #CP.Y
    IF #CP.Mode > 0 AND (#CP.X < #CP.XMin OR #CP.X > #CP.XMax OR #CP.Y < #CP.YMin OR #CP.Y > #CP.YMax) THEN RETURN 0
    IF #CP.Mode > 0 AND (#CP.Z < #CP.MinZ OR #CP.Z >= #CP.ClearZ) THEN RETURN 0
    #CP.UID = #MovingParts.0.UID
    RETURN 1
ENDFUNCTION
