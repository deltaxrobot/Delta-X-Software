; SOFTWARE PREVIEW. Requires a saved TrayToRobot and PickPositions in this project.
; Source XY must be tray coordinates in the transform's source unit.
; Output XY must be millimetres in the robot work frame.
assert(#Geometry.Points.PickPositions.Count > 0, "PickPositions has no first point")
#Learn.TrayX = #Geometry.Points.PickPositions.0.X
#Learn.TrayY = #Geometry.Points.PickPositions.0.Y
#Learn.RobotXY = #Geometry.Transforms.TrayToRobot.Map(#Learn.TrayX,#Learn.TrayY)
logMessage("Inspect Learn.RobotXY and compare with an independent measurement")

; Optional machine-specific commissioning steps, NOT part of the preview:
; Confirm known position, correct robot/work origin and absolute mode.
; Teach a robot-frame Z and a suitable positive feed as project variables first.
; Do not use tray Z as robot Z. A single linear move does not avoid obstacles.
; robot0 G90
; robot0 G01 X[#Learn.RobotXY.X] Y[#Learn.RobotXY.Y] Z[#Setup.RobotZ] F[#Setup.Feed]
