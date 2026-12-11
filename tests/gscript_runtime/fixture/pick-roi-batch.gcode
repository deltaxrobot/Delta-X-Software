; Test fixture for GScriptRuntimeTest::pickRoiBatch. A frozen copy of a
; stationary color-sort program; the test runs it against a simulated robot
; and camera. The poses below belong to one bench cell: do not run this file
; on a robot.
; Stationary Delta X 2 color sort. One batch per Run.
; Mode 0 inspects the pick ROI. Mode 1 attempts each initial part once.
#Table.Mode = 0
#Table.Taught = 0       ; Set after verifying the selected release poses on the cell.
#Table.MatchMm = 6      ; Max drift between stationary observations
#Table.ClearZ = -275
#Table.XYFeed = 100
#Table.ZFeed = 50
; Measured pick contact. Drop poses assume the same stationary, level support.
; Release 10 mm above first-part contact, in four zones outside the pick window.
#Table.PickZ = -345
#Table.RedX = 80
#Table.RedY = -45
#Table.RedZ = -335
#Table.OrangeX = 40
#Table.OrangeY = -40
#Table.OrangeZ = -335
#Table.GreenX = -38
#Table.GreenY = -2
#Table.GreenZ = -335
#Table.PurpleX = -64
#Table.PurpleY = 28
#Table.PurpleZ = -335

assert(#Table.Mode == 0 OR #Table.Mode == 1, "Choose inspect or sort")
pauseCamera()
#Table.Attempted = 0
#Table.LeftSource = 0
#Table.Missed = 0
#Table.Skipped = 0
IF #Table.Mode == 1
    assert(#Table.Taught == 1, "Verify the configured pick and drop poses")
    assert(#Table.ClearZ > #Table.PickZ AND #Table.ClearZ > #Table.RedZ AND #Table.ClearZ > #Table.OrangeZ AND #Table.ClearZ > #Table.GreenZ AND #Table.ClearZ > #Table.PurpleZ, "Check clearance heights")
    assert(#Table.MatchMm > 0, "Set a positive matching distance")
    robot0 G90
    ParkForImage()
ENDIF
detect("detect0", "Batch")
assert(#VisionLists.Batch.PickRoi == 1, "Enable Pick ROI in Vision > Parts > Tools")
logMessage("Parts in pick ROI:")
logMessage(#VisionLists.Batch.Count)
IF #Table.Mode == 1
    assert(#VisionLists.Batch.TestMedia == 0 AND #VisionLists.Batch.Ambiguous == 0, "A clear live image is required")
    CheckDrop(#Table.RedX, #Table.RedY)
    CheckDrop(#Table.OrangeX, #Table.OrangeY)
    CheckDrop(#Table.GreenX, #Table.GreenY)
    CheckDrop(#Table.PurpleX, #Table.PurpleY)
ENDIF
#Table.Index = 0
WHILE #Table.Index < #VisionLists.Batch.Count
    readDetection("Batch", #Table.Index, "Seed")
    #Table.Type = #VisionItems.Seed.Type
    #Table.SeedX = #VisionItems.Seed.X
    #Table.SeedY = #VisionItems.Seed.Y
    logMessage("Type, source X, Y:")
    logMessage(#Table.Type)
    logMessage(#Table.SeedX)
    logMessage(#Table.SeedY)
    IF #Table.Mode == 1 AND #VisionItems.Seed.Found == 1 AND #VisionItems.Seed.Ignored == 0
        TrySeed()
    ENDIF
    #Table.Index = #Table.Index + 1
ENDWHILE
resumeCamera()
IF #Table.Mode == 1
    logMessage("Batch finished. Attempted, left source, missed, skipped:")
    logMessage(#Table.Attempted)
    logMessage(#Table.LeftSource)
    logMessage(#Table.Missed)
    logMessage(#Table.Skipped)
ENDIF

FUNCTION CheckDrop(x, y)
    assert(#x < #VisionLists.Batch.MinX OR #x > #VisionLists.Batch.MaxX OR #y < #VisionLists.Batch.MinY OR #y > #VisionLists.Batch.MaxY, "A drop center is inside the pick ROI")
ENDFUNCTION

FUNCTION TrySeed()
    #Table.Selected = 0
    ChooseDestination()
    IF #Table.Selected == 0
        #Table.Skipped = #Table.Skipped + 1
        logMessage("Skipped unknown color")
        RETURN
    ENDIF
    ; Reject overlapping matching neighborhoods so one part cannot be claimed twice.
    #Table.Other = 0
    WHILE #Table.Other < #VisionLists.Batch.Count
        IF #Table.Other != #Table.Index
            readDetection("Batch", #Table.Other, "Neighbor")
            #Table.DX = #VisionItems.Neighbor.X - #Table.SeedX
            #Table.DY = #VisionItems.Neighbor.Y - #Table.SeedY
            IF #VisionItems.Neighbor.Type == #Table.Type AND #Table.DX * #Table.DX + #Table.DY * #Table.DY <= 4 * #Table.MatchMm * #Table.MatchMm
                #Table.Skipped = #Table.Skipped + 1
                logMessage("Skipped close same-color parts")
                RETURN
            ENDIF
        ENDIF
        #Table.Other = #Table.Other + 1
    ENDWHILE
    ObserveSeed()
    IF #Table.Matches != 1
        #Table.Skipped = #Table.Skipped + 1
        logMessage("Skipped moved or missing part")
        RETURN
    ENDIF
    #Table.Before = #Table.SameColor
    PlaceOne()
    #Table.Attempted = #Table.Attempted + 1
    ParkForImage()
    ObserveSeed()
    IF #Table.Matches > 0
        #Table.Missed = #Table.Missed + 1
        logMessage("Pick missed: part still at source. Check vacuum and pick height.")
    ELIF #Table.SameColor >= #Table.Before
        #Table.Missed = #Table.Missed + 1
        logMessage("Pick unconfirmed: color count did not decrease in the pick ROI.")
    ELSE
        #Table.LeftSource = #Table.LeftSource + 1
    ENDIF
ENDFUNCTION

FUNCTION ObserveSeed()
    detect("detect0", "Observed")
    assert(#VisionLists.Observed.PickRoi == 1 AND #VisionLists.Observed.TestMedia == 0 AND #VisionLists.Observed.Ambiguous == 0, "Check ROI, live input and overlapping parts")
    assert(#VisionLists.Observed.Revision == #VisionLists.Batch.Revision, "Vision changed during the batch")
    #Table.Matches = 0
    #Table.SameColor = 0
    #Table.Row = 0
    WHILE #Table.Row < #VisionLists.Observed.Count
        readDetection("Observed", #Table.Row, "Candidate")
        IF #VisionItems.Candidate.Found == 1 AND #VisionItems.Candidate.Ignored == 0 AND #VisionItems.Candidate.Type == #Table.Type
            #Table.SameColor = #Table.SameColor + 1
            #Table.DX = #VisionItems.Candidate.X - #Table.SeedX
            #Table.DY = #VisionItems.Candidate.Y - #Table.SeedY
            IF #Table.DX * #Table.DX + #Table.DY * #Table.DY <= #Table.MatchMm * #Table.MatchMm
                #Table.Matches = #Table.Matches + 1
                #Table.X = #VisionItems.Candidate.X
                #Table.Y = #VisionItems.Candidate.Y
            ENDIF
        ENDIF
        #Table.Row = #Table.Row + 1
    ENDWHILE
ENDFUNCTION

FUNCTION ChooseDestination()
    IF #Table.Type == 1
        Destination(#Table.RedX, #Table.RedY, #Table.RedZ)
    ELIF #Table.Type == 2
        Destination(#Table.OrangeX, #Table.OrangeY, #Table.OrangeZ)
    ELIF #Table.Type == 4
        Destination(#Table.GreenX, #Table.GreenY, #Table.GreenZ)
    ELIF #Table.Type == 5
        Destination(#Table.PurpleX, #Table.PurpleY, #Table.PurpleZ)
    ENDIF
ENDFUNCTION

FUNCTION Destination(x, y, z)
    #Table.DropX = #x
    #Table.DropY = #y
    #Table.DropZ = #z
    #Table.Selected = 1
ENDFUNCTION

FUNCTION ParkForImage()
    robot0 G01 Z[#Table.ClearZ] F[#Table.ZFeed]
    robot0 G01 X0 Y0 F[#Table.XYFeed]
    robot0 G01 Z-238 F[#Table.ZFeed]
    FOR #Table.Poll = 1 TO 25
        send(robot0, "PositionOffset", #Table.At, 1500)
        IF #abs(#Table.At.X) < 0.5 AND #abs(#Table.At.Y) < 0.5 AND #abs(#Table.At.Z + 238) < 0.5
            RETURN
        ENDIF
        delay(40)
    ENDFOR
    assert(0, "Park position not confirmed")
ENDFUNCTION

FUNCTION PlaceOne()
    robot0 G01 Z[#Table.ClearZ] F[#Table.ZFeed]
    robot0 G01 X[#Table.X] Y[#Table.Y] F[#Table.XYFeed]
    robot0 G01 Z[#Table.PickZ] F[#Table.ZFeed]
    robot0 M03
    delay(400)
    robot0 G01 Z[#Table.ClearZ] F[#Table.ZFeed]
    robot0 G01 X[#Table.DropX] Y[#Table.DropY] F[#Table.XYFeed]
    robot0 G01 Z[#Table.DropZ] F[#Table.ZFeed]
    robot0 M05
    delay(300)
    robot0 G01 Z[#Table.ClearZ] F[#Table.ZFeed]
ENDFUNCTION
