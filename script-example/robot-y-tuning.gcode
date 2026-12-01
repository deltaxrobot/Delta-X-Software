; Live A/B test. Verify clearance for the entire Y range before running.
#AB.PointA = -100
#AB.PointB = 100
#AB.StopAtA = 0

SELECT robot0
robot0 G90
WHILE 1 == 1
    robot0 G01 Y[#max(-100,#min(100,#AB.PointA))] F[40] A[150] S[0] E[0] J[2000]
    IF #AB.StopAtA != 0
        BREAK
    ENDIF
    M98 Pdelay(700)
    IF #AB.StopAtA != 0
        BREAK
    ENDIF
    robot0 G01 Y[#max(-100,#min(100,#AB.PointB))] F[40] A[150] S[0] E[0] J[2000]
    M98 Pdelay(700)
ENDWHILE
