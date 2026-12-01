; Delta X 2 | one sample part | the conveyor keeps running.
; Uses current G-Script commands. Configure tracking0 and MovingParts first.
; Run the conveyor separately. Only this script may request inspection frames.

; 0 = plan only; 1 = raised approach only; 2 = one timed pickup attempt.
#MP.Mode = 0
#MP.GeometryVerified = 0
#MP.TimedGripVerified = 0

; Measured belt velocity in robot-base XY (mm/s), not encoder counts.
#MP.Vx = 0
#MP.Vy = 0
; Estimated time from the tracking result to arrival/contact (ms), separately.
#MP.HoverLeadMs = 0
#MP.ContactLeadMs = 0
#MP.MaxFrameAgeMs = 300
#MP.MaxFrames = 12
#MP.SampleGapMs = 60

; Teach and validate the pick window, clearance height and Z limits (mm).
#MP.XMin = 0
#MP.XMax = 0
#MP.YMin = 0
#MP.YMax = 0
#MP.ZMin = 0
#MP.SafeZ = 0
; Z of the top of the part = C + A*X + B*Y. For a level belt use A = B = 0.
#MP.ZC = 0
#MP.ZA = 0
#MP.ZB = 0
#MP.DropX = 0
#MP.DropY = 0
#MP.DropZ = 0
#MP.TravelF = 0
#MP.PickF = 0

; Verify the installed robot's vacuum commands before using mode 2.
#MP.VacuumOn = ""
#MP.VacuumOff = ""
#MP.GripMs = 0
#MP.ReleaseMs = 0
; Worst measured interval from contact to clearance, including I/O and lift.
#MP.ContactToClearMs = 0
; Maximum relative displacement allowed while the cup is near the moving part.
#MP.MaxSlipMm = 0

#MP.Result = "SEARCHING"
#MP.PredictionValid = 0
#MP.BeltSpeed = #sqrt(#MP.Vx * #MP.Vx + #MP.Vy * #MP.Vy)
M98 Passert(#MP.Mode == 0 OR #MP.Mode == 1 OR #MP.Mode == 2, "Invalid mode")
M98 Passert(#MP.MaxFrames >= 2 AND #MP.MaxFrames <= 50, "Invalid frame limit")
M98 Passert(#MP.MaxFrameAgeMs > 0 AND #MP.MaxFrameAgeMs <= 1000, "Invalid frame age limit")
IF #MP.Mode > 0
    M98 Passert(#MP.GeometryVerified == 1, "Teach the geometry and verify clearance first")
    M98 Passert(#MP.BeltSpeed > 0 AND #MP.HoverLeadMs > 0, "Measure belt speed and hover lead time")
    M98 Passert(#MP.XMin < #MP.XMax AND #MP.YMin < #MP.YMax AND #MP.ZMin < #MP.SafeZ, "Invalid pick window")
    M98 Passert(#MP.TravelF > 0, "Teach a travel feed rate")
ENDIF
IF #MP.Mode == 2
    M98 Passert(#MP.TimedGripVerified == 1, "Validate a stationary pickup and the slip limit first")
    M98 Passert(#MP.PickF > 0 AND #MP.ContactLeadMs > 0, "Teach the pick feed and contact lead time")
    M98 Passert(#MP.DropZ >= #MP.ZMin AND #MP.DropZ < #MP.SafeZ, "Invalid drop height")
    M98 Passert(#MP.VacuumOn != "" AND #MP.VacuumOff != "", "Enter verified vacuum commands")
    M98 Passert(#MP.GripMs > 0 AND #MP.ReleaseMs > 0, "Enter measured vacuum timings")
    M98 Passert(#MP.ContactToClearMs > #MP.GripMs AND #MP.MaxSlipMm > 0, "Enter the contact-to-clearance timing and slip limit")
    #MP.ExpectedSlipMm = #MP.BeltSpeed * #MP.ContactToClearMs / 1000
    M98 Passert(#MP.ExpectedSlipMm <= #MP.MaxSlipMm, "Belt motion exceeds the timed-pick slip limit")
ENDIF

; Preview must already be stopped and drained before a run. Leave it stopped.
M98 PpauseCamera
#MP.AnchorUID = -1
#MP.Acquired = 0
FOR #MP.Frame = 1 TO #MP.MaxFrames
    #MP.Fresh = #CaptureOne()
    IF #MP.Fresh == 1
        IF #MP.SeenUID == #MP.AnchorUID
            #MP.Dx = #MP.SeenX - #MP.AnchorX
            #MP.Dy = #MP.SeenY - #MP.AnchorY
            #MP.Forward = #MP.Dx * #MP.Vx + #MP.Dy * #MP.Vy
            IF #MP.Mode == 0 OR #MP.Forward > 0
                #MP.Acquired = 1
                BREAK
            ENDIF
        ENDIF
        #MP.AnchorUID = #MP.SeenUID
        #MP.AnchorX = #MP.SeenX
        #MP.AnchorY = #MP.SeenY
    ELSE
        #MP.AnchorUID = -1
    ENDIF
    M98 Pdelay(#MP.SampleGapMs)
ENDFOR

IF #MP.Acquired == 0
    #MP.Result = "NO_SINGLE_FRESH_PART"
    M98 PlogMessage("Moving pick: no single fresh part in consecutive frames")
ELSE
    #MP.ObservedX = #MP.SeenX
    #MP.ObservedY = #MP.SeenY
    #MP.PreviewLeadMs = #MP.HoverLeadMs
    IF #MP.Mode == 0 AND #MP.ContactLeadMs > 0
        #MP.PreviewLeadMs = #MP.ContactLeadMs
    ENDIF
    #MP.Planned = #Predict(#MP.PreviewLeadMs)
    IF #MP.Mode == 0
        #MP.Result = "PLAN_ONLY"
        M98 PlogMessage("Moving pick: inspect MP.ObservedX/Y, MP.NextX/Y/Z and MP.PredictionValid")
    ELSE
        M98 Passert(#MP.Planned == 1, "Predicted approach is outside the taught pick window")
        ; Start already homed and at the manually verified clearance height.
        robot0 G90
        robot0 G01 X[#MP.NextX] Y[#MP.NextY] Z[#MP.SafeZ] F[#MP.TravelF]
        #MP.Result = "HOVER_COMPLETE"

        IF #MP.Mode == 2
            ; Freeze the chosen UID; never replace it with a different part.
            #MP.Fresh = #CaptureOne()
            M98 Passert(#MP.Fresh == 1 AND #MP.SeenUID == #MP.AnchorUID, "Chosen part lost before descent")
            #MP.Forward = (#MP.SeenX - #MP.ObservedX) * #MP.Vx + (#MP.SeenY - #MP.ObservedY) * #MP.Vy
            M98 Passert(#MP.Forward > 0, "Part did not advance in the expected direction")
            #MP.Planned = #Predict(#MP.ContactLeadMs)
            M98 Passert(#MP.Planned == 1, "Predicted contact is outside the taught pick window")
            M98 Passert(#MP.NextZ >= #MP.ZMin AND #MP.NextZ < #MP.SafeZ, "Predicted contact height is out of bounds")

            ; One timed intercept, not continuous conveyor following.
            robot0 G01 X[#MP.NextX] Y[#MP.NextY] Z[#MP.NextZ] F[#MP.PickF]
            M98 Psend(robot0, #MP.VacuumOn)
            M98 Pdelay(#MP.GripMs)
            robot0 G01 Z[#MP.SafeZ] F[#MP.PickF]
            robot0 G01 X[#MP.DropX] Y[#MP.DropY] Z[#MP.SafeZ] F[#MP.TravelF]
            robot0 G01 Z[#MP.DropZ] F[#MP.PickF]
            M98 Psend(robot0, #MP.VacuumOff)
            M98 Pdelay(#MP.ReleaseMs)
            robot0 G01 Z[#MP.SafeZ] F[#MP.PickF]
            #MP.Result = "TIMED_CYCLE_UNVERIFIED"
        ENDIF
    ENDIF
ENDIF

FUNCTION CaptureOne()
    LOCAL #previous = #Tracking.0.LastCommittedFrameId
    M98 PcaptureAndDetect(0)
    ; The capture reply can arrive before the variable snapshot is published.
    M98 PwaitUntil(#Tracking.0.LastCommittedFrameId > #previous, 500, 10, "New tracking snapshot missing")
    IF #Tracking.0.State != "READY" OR #MovingParts.Count != 1
        #MP.SampleStatus = "TRACKING_NOT_READY_OR_PART_COUNT"
        RETURN 0
    ENDIF
    ; The runtime exposes the tracking Boolean as the text "true".
    IF #MovingParts.0.Confirmed != "true" OR #MovingParts.0.MissedFrames != 0
        #MP.SampleStatus = "PART_NOT_CONFIRMED_OR_MISSED"
        RETURN 0
    ENDIF
    #MP.FrameAgeMs = #Tracking.0.LastCommitLatencyMs + #Tracking.0.VisionAgeMs
    IF #MP.FrameAgeMs > #MP.MaxFrameAgeMs
        #MP.SampleStatus = "FRAME_TOO_OLD"
        RETURN 0
    ENDIF
    #MP.SeenUID = #MovingParts.0.UID
    #MP.SeenX = #MovingParts.0.X
    #MP.SeenY = #MovingParts.0.Y
    #MP.SampleStatus = "FRESH"
    RETURN 1
ENDFUNCTION

FUNCTION Predict(leadMs)
    LOCAL #seconds = (#MP.FrameAgeMs + #leadMs) / 1000
    #MP.NextX = #MP.SeenX + #MP.Vx * #seconds
    #MP.NextY = #MP.SeenY + #MP.Vy * #seconds
    #MP.NextZ = #MP.ZC + #MP.ZA * #MP.NextX + #MP.ZB * #MP.NextY
    #MP.PredictionValid = 0
    IF #MP.BeltSpeed <= 0 OR #leadMs <= 0
        RETURN 0
    ENDIF
    IF #MP.Mode > 0
        IF #MP.SeenX < #MP.XMin OR #MP.SeenX > #MP.XMax OR #MP.SeenY < #MP.YMin OR #MP.SeenY > #MP.YMax
            RETURN 0
        ENDIF
        IF #MP.NextX < #MP.XMin OR #MP.NextX > #MP.XMax OR #MP.NextY < #MP.YMin OR #MP.NextY > #MP.YMax
            RETURN 0
        ENDIF
    ENDIF
    #MP.PredictionValid = 1
    RETURN #MP.PredictionValid
ENDFUNCTION
