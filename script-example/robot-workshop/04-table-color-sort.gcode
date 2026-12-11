; Stationary color sorting. No conveyor, encoder, or tracking list.
; Mode 0 = inspect only (no robot commands), 1 = clearance-only, 2 = pick and place.
#Sort.Mode = 0
#Sort.Cycles = 1       ; 0 = repeat (live pick mode only)
#Sort.Taught = 0      ; Set to 1 only after checking all poses, limits, offsets and I/O.
#Sort.ParkX = 0
#Sort.ParkY = 0
#Sort.SafeZ = 0
#Sort.PickZ = 0
#Sort.DropZ = 0
#Sort.MinX = 0
#Sort.MaxX = 0
#Sort.MinY = 0
#Sort.MaxY = 0
#Sort.XYFeed = 0
#Sort.ZFeed = 0
#Sort.VacuumOn = ""
#Sort.VacuumOff = ""
#Sort.GripMs = 250
#Sort.ReleaseMs = 250

; Enter the Type IDs shown in Detector Tools and the measured drop coordinates.
#Sort.GreenType = 1
#Sort.RedType = 2
#Sort.YellowType = 3
#Sort.WhiteType = 4
#Sort.GreenX = 0
#Sort.GreenY = 0
#Sort.RedX = 0
#Sort.RedY = 0
#Sort.YellowX = 0
#Sort.YellowY = 0
#Sort.WhiteX = 0
#Sort.WhiteY = 0

assert(#Sort.Mode == 0 OR #Sort.Mode == 1 OR #Sort.Mode == 2, "Choose mode 0, 1, or 2")
pauseCamera()
IF #Sort.Mode == 0
    detect("detect0", "Parts", 1)
    logMessage("Objects:")
    logMessage(#VisionLists.Parts.Count)
    logMessage("Ambiguous observations excluded:")
    logMessage(#VisionLists.Parts.Ambiguous)
ELSE
    assert(#Sort.Taught == 1, "Teach and verify the cell before enabling motion")
    assert(#Sort.XYFeed > 0 AND #Sort.ZFeed > 0, "Set verified feed rates")
    assert(#Sort.SafeZ > #Sort.PickZ AND #Sort.SafeZ > #Sort.DropZ, "Clearance must be above pick and drop")
    assert(#Sort.MinX < #Sort.MaxX AND #Sort.MinY < #Sort.MaxY, "Set verified XY bounds")
    CheckXY(#Sort.ParkX, #Sort.ParkY)
    CheckXY(#Sort.GreenX, #Sort.GreenY)
    CheckXY(#Sort.RedX, #Sort.RedY)
    CheckXY(#Sort.YellowX, #Sort.YellowY)
    CheckXY(#Sort.WhiteX, #Sort.WhiteY)
    IF #Sort.Mode == 2
        assert(#Sort.VacuumOn != "" AND #Sort.VacuumOff != "", "Set verified vacuum commands")
    ENDIF

    ; Check the live camera and mapping before sending any motion command.
    detect("detect0", "Preflight")
    assert(#VisionLists.Preflight.TestMedia == 0, "A live camera is required for motion")
    robot0 G90
    #Sort.Cycle = 0
    WHILE #Sort.Cycle == 0 OR (#Sort.Mode == 2 AND (#Sort.Cycles == 0 OR #Sort.Cycle < #Sort.Cycles))
        Park()
        detect("detect0", "Parts")
        #Sort.Index = 0
        WHILE #Sort.Index < #VisionLists.Parts.Count
            readDetection("Parts", #Sort.Index, "Part")
            assert(#VisionItems.Part.Found == 1, "Detection row is unavailable")
            #Sort.Routed = 0
            IF #VisionItems.Part.Ignored == 0
                ChooseDrop()
                IF #Sort.Routed == 1
                    PlacePart()
                ENDIF
            ENDIF
            #Sort.Index = #Sort.Index + 1
        ENDWHILE
        #Sort.Cycle = #Sort.Cycle + 1
        delay(250)
    ENDWHILE
    Park()
ENDIF

FUNCTION CheckXY(x, y)
    assert(#x >= #Sort.MinX AND #x <= #Sort.MaxX AND #y >= #Sort.MinY AND #y <= #Sort.MaxY, "XY outside the taught box")
ENDFUNCTION

FUNCTION Park()
    robot0 G01 Z[#Sort.SafeZ] F[#Sort.ZFeed]
    robot0 G01 X[#Sort.ParkX] Y[#Sort.ParkY] F[#Sort.XYFeed]
    #Sort.Check = 0
    WHILE #Sort.Check < 25
        send(robot0, "PositionOffset", #Sort.At, 1500)
        IF #abs(#Sort.At.X - #Sort.ParkX) < 0.5 AND #abs(#Sort.At.Y - #Sort.ParkY) < 0.5 AND #abs(#Sort.At.Z - #Sort.SafeZ) < 0.5
            RETURN
        ENDIF
        delay(40)
        #Sort.Check = #Sort.Check + 1
    ENDWHILE
    assert(0, "Park position not confirmed")
ENDFUNCTION

FUNCTION ChooseDrop()
    IF #VisionItems.Part.Type == #Sort.GreenType
        SetDrop(#Sort.GreenX, #Sort.GreenY)
    ELIF #VisionItems.Part.Type == #Sort.RedType
        SetDrop(#Sort.RedX, #Sort.RedY)
    ELIF #VisionItems.Part.Type == #Sort.YellowType
        SetDrop(#Sort.YellowX, #Sort.YellowY)
    ELIF #VisionItems.Part.Type == #Sort.WhiteType
        SetDrop(#Sort.WhiteX, #Sort.WhiteY)
    ENDIF
ENDFUNCTION

FUNCTION SetDrop(x, y)
    #Sort.PlaceX = #x
    #Sort.PlaceY = #y
    #Sort.Routed = 1
ENDFUNCTION

FUNCTION PlacePart()
    CheckXY(#VisionItems.Part.X, #VisionItems.Part.Y)
    robot0 G01 X[#VisionItems.Part.X] Y[#VisionItems.Part.Y] F[#Sort.XYFeed]
    IF #Sort.Mode == 2
        robot0 G01 Z[#Sort.PickZ] F[#Sort.ZFeed]
        send(robot0, #Sort.VacuumOn)
        delay(#Sort.GripMs)
        robot0 G01 Z[#Sort.SafeZ] F[#Sort.ZFeed]
    ENDIF
    robot0 G01 X[#Sort.PlaceX] Y[#Sort.PlaceY] F[#Sort.XYFeed]
    IF #Sort.Mode == 2
        robot0 G01 Z[#Sort.DropZ] F[#Sort.ZFeed]
        send(robot0, #Sort.VacuumOff)
        delay(#Sort.ReleaseMs)
        robot0 G01 Z[#Sort.SafeZ] F[#Sort.ZFeed]
    ENDIF
ENDFUNCTION
