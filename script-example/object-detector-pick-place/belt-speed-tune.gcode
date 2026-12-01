; Match a continuously running belt by eye. Robot 0 only.
; Teach A at a clear height above the belt. Check the full A–B line at that Z.
#BeltTune.Move = 0
#BeltTune.Ax = 0
#BeltTune.Ay = 0
#BeltTune.Z = -238
#BeltTune.Speed = 35
#BeltTune.Angle = 0
#BeltTune.Stroke = 60
#BeltTune.ReturnSpeed = 90
#BeltTune.Cycles = 3

; Units are mm, mm/s and degrees. 0 deg = +X, 90 deg = +Y.
; A and B share one Z. This test is for a level belt.
M98 Passert(#BeltTune.Move == 0 OR #BeltTune.Move == 1, "Move must be 0 or 1")
M98 Passert(#BeltTune.Speed > 0, "Enter a positive belt speed")
M98 Passert(#BeltTune.ReturnSpeed > #BeltTune.Speed, "Return speed must exceed tracking speed")
M98 Passert(#BeltTune.Stroke > 0, "Enter a positive stroke")
M98 Passert(#BeltTune.Angle >= -180 AND #BeltTune.Angle <= 180, "Enter an angle from -180 to 180 degrees")
M98 Passert(#BeltTune.Cycles >= 1 AND #BeltTune.Cycles <= 20 AND #BeltTune.Cycles == #floor(#BeltTune.Cycles), "Enter 1 to 20 cycles")

#BeltTune.Dx = #cos(#BeltTune.Angle)
#BeltTune.Dy = #sin(#BeltTune.Angle)
#BeltTune.Bx = #BeltTune.Ax + #BeltTune.Stroke * #BeltTune.Dx
#BeltTune.By = #BeltTune.Ay + #BeltTune.Stroke * #BeltTune.Dy
#BeltTune.NominalSeconds = #BeltTune.Stroke / #BeltTune.Speed
#BeltTune.Completed = 0

IF #BeltTune.Move == 0 THEN
 M98 PlogMessage("Preview only. Check BeltTune.Bx and BeltTune.By in Watch.")
ELSE
 SELECT robot0
 M98 Psend(robot0, "Position", #BeltTune.StartPose, 3000)
 IF #abs(#BeltTune.StartPose.Z - #BeltTune.Z) > 0.5 THEN
  M98 PlogMessage("Jog to the taught test height before running.")
 ELSE
  G90
  G01 X[#BeltTune.Ax] Y[#BeltTune.Ay] Z[#BeltTune.Z] F[#BeltTune.ReturnSpeed]
  FOR #BeltTune.Cycle = 1 TO #BeltTune.Cycles
   M98 PbeltCycle(300)
   G01 X[#BeltTune.Bx] Y[#BeltTune.By] Z[#BeltTune.Z] F[#BeltCycle.Outbound]
   G01 X[#BeltTune.Ax] Y[#BeltTune.Ay] Z[#BeltTune.Z] F[#BeltCycle.Return]
   #BeltTune.Completed = #BeltTune.Cycle
  ENDFOR
  M98 PbeltAtA()
 ENDIF
ENDIF
