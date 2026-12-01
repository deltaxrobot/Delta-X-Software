; Delta X 2 / Robot 1: Home, then move from Pick to Place.
; Run moves the robot. Clear the path first. Vacuum is off by default.
#Fixed.RunRobot = 1
#Fixed.PickX = -45
#Fixed.PickY = -20
#Fixed.PlaceX = 45
#Fixed.PlaceY = -20
#Fixed.TaughtZ = 0       ; Teach the part height before setting vacuum commands.
#Fixed.VacuumOn = ""
#Fixed.VacuumOff = ""

IF #Fixed.RunRobot == 1
    assert(#robot0.Model == 1, "Set Robot 1 to Delta X 2")
    IF #Fixed.VacuumOn != "" OR #Fixed.VacuumOff != ""
        assert(#Fixed.VacuumOn != "" AND #Fixed.VacuumOff != "", "Set both verified vacuum commands")
        assert(#Fixed.TaughtZ >= -335 AND #Fixed.TaughtZ <= -315, "Teach a contact Z between -335 and -315 mm")
    ENDIF

    send(robot0, "G28", #Fixed.MachineHome)
    send(robot0, "PositionOffset", #Fixed.WorkHome, 3000)
    #Fixed.SameXY = (#Fixed.MachineHome.X == #Fixed.WorkHome.X) AND (#Fixed.MachineHome.Y == #Fixed.WorkHome.Y)
    assert(#Fixed.SameXY AND #Fixed.MachineHome.Z == #Fixed.WorkHome.Z, "This demo requires zero work offsets")
    assert(#Fixed.MachineHome.Z > -300 AND #Fixed.MachineHome.Z < 0, "Home Z must be above the travel plane")
    #Fixed.SafeZ = -300
    ; Try Home Z minus 80, within the demo band. -335 leaves 10 mm above -345.
    #Fixed.ContactZ = #max(-335, #min(-315, #Fixed.MachineHome.Z - 80))
    IF #Fixed.VacuumOn != "" THEN #Fixed.ContactZ = #Fixed.TaughtZ

    robot0 G90
    robot0 G01 Z[#Fixed.SafeZ] F20

    ; Pick: approach, lower, grip, lift.
    robot0 G01 X[#Fixed.PickX] Y[#Fixed.PickY] F40
    robot0 G01 Z[#Fixed.ContactZ] F20
    IF #Fixed.VacuumOn != ""
        send(robot0, #Fixed.VacuumOn)
        delay(300)
    ENDIF
    robot0 G01 Z[#Fixed.SafeZ] F20

    ; Place: approach, lower, release, lift.
    robot0 G01 X[#Fixed.PlaceX] Y[#Fixed.PlaceY] F40
    robot0 G01 Z[#Fixed.ContactZ] F20
    IF #Fixed.VacuumOff != ""
        send(robot0, #Fixed.VacuumOff)
        delay(300)
    ENDIF
    robot0 G01 Z[#Fixed.SafeZ] F20
ELSE
    logMessage("Preview: Home -> Pick -> Place. No robot commands sent.")
ENDIF
