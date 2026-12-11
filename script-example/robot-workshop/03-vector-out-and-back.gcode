; Move to A, follow a straight line to B, then return to A.
#VectorRun.RunRobot = 0
#VectorRun.AX = 0
#VectorRun.AY = 0
#VectorRun.Distance = 50
#VectorRun.AngleDeg = 0
#VectorRun.Direction = 1
; Angle: 0 along +X, +90 along +Y. Direction: 1 forward, -1 reverse.

#VectorRun.BX = #VectorRun.AX + #VectorRun.Direction * #VectorRun.Distance * #cos(#VectorRun.AngleDeg)
#VectorRun.BY = #VectorRun.AY + #VectorRun.Direction * #VectorRun.Distance * #sin(#VectorRun.AngleDeg)
logMessage("B coordinates: X, Y")
logMessage(#VectorRun.BX)
logMessage(#VectorRun.BY)

IF #VectorRun.RunRobot == 1
    ; Start at Home after checking the whole path.
    assert(#robot0.HOME_Z < 0, "Home robot0 first")
    #VectorRun.Z = #robot0.HOME_Z - 60
    robot0 G90
    robot0 G01 Z[#VectorRun.Z] F20
    robot0 G01 X[#VectorRun.AX] Y[#VectorRun.AY] F40
    robot0 G01 X[#VectorRun.BX] Y[#VectorRun.BY] F20
    robot0 G01 X[#VectorRun.AX] Y[#VectorRun.AY] F20
ENDIF
