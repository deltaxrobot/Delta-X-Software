#ListPick.RunRobot = 0
; Keep 0 for Add Random. For 1, use only taught XY points and verify settings.
#ListPick.XMin = -200
#ListPick.XMax = 200
#ListPick.YMin = -200
#ListPick.YMax = 200
#ListPick.ClearZ = 0
#ListPick.PickZ = 0
#ListPick.DropX = 0
#ListPick.DropY = 0
#ListPick.DropZ = 0
#ListPick.Feed = 0
#ListPick.VacuumOn = ""
#ListPick.VacuumOff = ""
#ListPick.ToolDelayMs = 0

#ListPick.Completed = 0
M98 Passert(#PickTestParts.Count >= 1 AND #PickTestParts.Count <= 8, "Add 1 to 8 objects to tracking0 / PickTestParts")
M98 Passert(#ListPick.RunRobot == 0 OR #ListPick.RunRobot == 1, "RunRobot must be 0 or 1")
IF #ListPick.RunRobot == 1
    M98 Passert(#ListPick.XMin < #ListPick.XMax AND #ListPick.YMin < #ListPick.YMax AND #ListPick.PickZ < #ListPick.ClearZ AND #ListPick.DropZ < #ListPick.ClearZ AND #ListPick.Feed > 0, "Teach the pick window, heights and feed")
    M98 Passert(#ListPick.VacuumOn != "" AND #ListPick.VacuumOff != "" AND #ListPick.ToolDelayMs > 0, "Set the verified tool commands and delay")
ENDIF

FOR #ListPick.Pass = 1 TO 8
    M98 PupdateTracking(0)
    M98 PclaimObject(0, #ListPick.Target, "tracking-list-test", #ListPick.XMin, #ListPick.XMax, #ListPick.YMin, #ListPick.YMax, -1, 60000)
    M98 Passert(#ListPick.Target.Status == "READY", "Tracking is not ready; check the test list and Virtual Encoder")
    IF #ListPick.Target.Found != "true" THEN BREAK

    IF #ListPick.RunRobot == 1
        robot0 G90
        robot0 G01 X[#ListPick.Target.X] Y[#ListPick.Target.Y] Z[#ListPick.ClearZ] F[#ListPick.Feed]
        robot0 G01 Z[#ListPick.PickZ]
        M98 Psend(robot0, #ListPick.VacuumOn)
        M98 Pdelay(#ListPick.ToolDelayMs)
        robot0 G01 Z[#ListPick.ClearZ]
        robot0 G01 X[#ListPick.DropX] Y[#ListPick.DropY] Z[#ListPick.ClearZ]
        robot0 G01 Z[#ListPick.DropZ]
        M98 Psend(robot0, #ListPick.VacuumOff)
        M98 Pdelay(#ListPick.ToolDelayMs)
        robot0 G01 Z[#ListPick.ClearZ]
    ENDIF
    ; Consume the test UID. This does not verify the physical grip.
    M98 PcompleteObject(0, #ListPick.Target.UID, "tracking-list-test")
    #ListPick.Completed = #ListPick.Completed + 1
ENDFOR
