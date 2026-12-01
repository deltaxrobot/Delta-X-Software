; Reference only. Replace geometry with measured values, clear boxes and stop workers.
; One source camera may feed multiple robots; output boxes require no second camera.
M98 PpocketClear(line)
M98 PpocketSetup(line, 1, 100, 0, 0, 0, 0, 0, 1, 0, 2000, 300)
; Align empty reference box at its datum; encoder must be stopped and freshly sampled. Its current reading becomes the run datum.
M98 PpocketArm(line)
M98 PpocketFrame(line, robot0, 80, 0, -250, 1, 0, 0, 0, 1, 0, 0, 0, 1)
M98 PpocketStatus(line, #Boxes)
M98 PpocketClaim(line, #Slot, robot0, 50, 110, -80, 80, 1500, 30000)
IF #Slot.Found == 1
    M98 PpocketRefresh(line, #Slot.Token, #Slot)
    ; BEFORE any physical placement begins it is safe to abandon the reservation.
    M98 PpocketRelease(line, #Slot.Token)
ENDIF
; Demonstrates the successful finish API, only after confirmed physical release:
IF 0
    M98 PpocketComplete(line, #Slot.Token)
ENDIF
