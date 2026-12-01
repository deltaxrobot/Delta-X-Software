; Object Detector command tour. No robot or I/O commands.
; Replace camera-a with the ID from Object Detector > Inspect > Copy G-Script.
; Requires an available live source and Blob enabled. Claims also require
; Track objects, confirmed tracks and a calibrated image-to-mm mapping.
; Start/Stop affect this camera for every script in the project.
#Camera = "camera-a"
M98 PvisionStart(#Camera)
M98 PvisionWait(#Camera, #Vision, 5000)
M98 PlogMessage(#Vision.Count)
M98 PvisionRead(#Camera, #Vision)
IF #Vision.Count > 0 THEN
  M98 PvisionObject(#Camera, 0, #Object)
  M98 PlogMessage(#Object.PixelX)
ENDIF
IF #Vision.Ready == 1 THEN
  M98 PvisionClaim(#Camera, #Pick, Blob, -1, 5000)
  IF #Pick.Found == 1 THEN
    M98 PvisionRelease(#Camera, #Pick.Token)
    M98 PvisionClaim(#Camera, #Pick, Blob, -1, 5000)
    IF #Pick.Found == 1 THEN
      ; Demonstrates acknowledgement only; no physical pick is performed.
      M98 PvisionComplete(#Camera, #Pick.Token)
    ENDIF
  ENDIF
ENDIF
M98 PvisionStop(#Camera)
