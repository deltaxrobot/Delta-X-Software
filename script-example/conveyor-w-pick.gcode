; Starter layout: calibrated camera0 and encoder0, belt in robot +X.
; One pickup. The belt keeps running.
SELECT robot0
G90
M05 D0
M98 Psend(conveyor0, "M311 35", #Reply, 1000)
M98 PvisionConveyor("camera0", 0, 1, 0)
M98 Pdelay(650)
M98 PvisionWait("camera0", #Frame, 2000)
M98 PvisionPick("camera0", #Pick, robot0, -90, 70, -80, -5, Blob, -1, 6000)
M98 Passert(#Pick.Found == 1, "No tracked part")
M98 PvisionRefresh("camera0", #Pick.Token, #Pick)
M98 Passert(#Pick.Compensated == 1, "No encoder compensation")
SYNC robot0 ([#Pick.VelocityX],[#Pick.VelocityY],0)
G01 X[#Pick.X] Y[#Pick.Y] Z-280 W45 F170 SYNC
M03 D0
; For hardware, bind this check to the gripper feedback input.
M98 Passert(#Sim.Grip == 1, "Missed moving part")
M98 PvisionComplete("camera0", #Pick.Token)
G01 Z-238 W90 F160
