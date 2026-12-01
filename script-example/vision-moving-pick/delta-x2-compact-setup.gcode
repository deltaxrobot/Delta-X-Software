; Run once in the same project as delta-x2-compact-pick.gcode.
; This file only writes Variables. Re-running it replaces the settings below.

; Robot-base XY velocity measured with the belt running (mm/s).
; Also configure tracking0's Virtual Encoder speed and direction in the UI.
#CP.Vx = 0
#CP.Vy = 0
#CP.HoverLeadMs = 0
#CP.ContactLeadMs = 0
#CP.MaxFrameAgeMs = 300

; Teach the small pick window, clearance and drop pose on the real machine.
#CP.XMin = 0
#CP.XMax = 0
#CP.YMin = 0
#CP.YMax = 0
#CP.MinZ = 0
#CP.ClearZ = 0
#CP.ZC = 0
#CP.ZA = 0
#CP.ZB = 0
#CP.DropX = 0
#CP.DropY = 0
#CP.DropZ = 0
#CP.TravelF = 0
#CP.PickF = 0

; Use the verified vacuum commands for this robot, and measure the timing.
#CP.VacuumOn = ""
#CP.VacuumOff = ""
#CP.GripMs = 0
#CP.ReleaseMs = 0
#CP.ContactToClearMs = 0
#CP.MaxSlipMm = 0
#CP.HoverVerified = 0
#CP.GripVerified = 0
#CP.ProfileLoaded = 1
