; Source-qualified ownership tour. No robot or output commands.
; Use a dedicated test camera, with Blob, confirmed tracking and calibration.
; Completion consumes its detected object; never run this in a production cell.
M98 PvisionStart(camera-a)
M98 PvisionWait(camera-a, #Vision, 5000)
IF #Vision.Ready == 1 THEN
  M98 PobjectClaim("camera:camera-a", #Pick, Blob, -1, 5000)
  IF #Pick.Found == 1 THEN
    M98 PobjectRelease("camera:camera-a", #Pick)
    M98 PobjectClaim("camera:camera-a", #Pick)
    IF #Pick.Found == 1 THEN
      ; Demonstrates acknowledgment only. A production program must verify
      ; actual grip and placement before completing its claim.
      M98 PobjectComplete("camera:camera-a", #Pick)
    ENDIF
  ENDIF
ENDIF
M98 PvisionStop(camera-a)
