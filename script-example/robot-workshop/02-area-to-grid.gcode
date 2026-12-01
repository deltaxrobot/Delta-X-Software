; Fill a tray row by row from repeatable random demo points. No camera or tracking.
#Grid.RunRobot = 0
#Grid.Rows = 2
#Grid.Columns = 3
#Grid.TrayX = 25
#Grid.TrayY = -25
#Grid.Spacing = 25
#Grid.VacuumOn = ""
#Grid.VacuumOff = ""

IF #Grid.RunRobot == 1
    ; Preview first. Place parts at the logged points and verify the full path from Home.
    assert(#Grid.VacuumOn != "" AND #Grid.VacuumOff != "", "Set the vacuum commands first")
    assert(#robot0.HOME_Z < 0, "Home robot0 first")
    #Grid.SafeZ = #robot0.HOME_Z - 45
    #Grid.ContactZ = #robot0.HOME_Z - 80
    robot0 G90
    robot0 G01 Z[#Grid.SafeZ] F20
ENDIF

#Grid.Seed = 731
FOR #Grid.Row = 0 TO (#Grid.Rows - 1)
    FOR #Grid.Column = 0 TO (#Grid.Columns - 1)
        ; One demo part near each source cell center (X: -90 to -35, Y: -35 to 35).
        #Grid.Seed = (#Grid.Seed * 109 + 1021) % 4096
        #Grid.PickX = -90 + (#Grid.Column + 0.3 + 0.4 * #Grid.Seed / 4096) * 55 / #Grid.Columns
        #Grid.Seed = (#Grid.Seed * 109 + 1021) % 4096
        #Grid.PickY = -35 + (#Grid.Row + 0.3 + 0.4 * #Grid.Seed / 4096) * 70 / #Grid.Rows
        #Grid.PlaceX = #Grid.TrayX + #Grid.Column * #Grid.Spacing
        #Grid.PlaceY = #Grid.TrayY + #Grid.Row * #Grid.Spacing

        logMessage("Pick X, Pick Y, Place X, Place Y:")
        logMessage(#Grid.PickX)
        logMessage(#Grid.PickY)
        logMessage(#Grid.PlaceX)
        logMessage(#Grid.PlaceY)

        IF #Grid.RunRobot == 1
            robot0 G01 X[#Grid.PickX] Y[#Grid.PickY] F40
            robot0 G01 Z[#Grid.ContactZ] F20
            send(robot0, #Grid.VacuumOn)
            delay(300)
            robot0 G01 Z[#Grid.SafeZ] F20
            robot0 G01 X[#Grid.PlaceX] Y[#Grid.PlaceY] F40
            robot0 G01 Z[#Grid.ContactZ] F20
            send(robot0, #Grid.VacuumOff)
            delay(300)
            robot0 G01 Z[#Grid.SafeZ] F20
        ENDIF
    ENDFOR
ENDFOR
