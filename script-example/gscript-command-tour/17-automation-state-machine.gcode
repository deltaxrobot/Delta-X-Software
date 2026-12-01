; Software-only sequence: bounded retries, local outcome, atomic station handoff.
; Start workers only after the coordinator initializes shared state.
#Cell.Station = 0
#Cell.Attempts = 0

FUNCTION awaitPart()
    LOCAL #ready = 0
    LOCAL #attempt = 0
    FOR #attempt = 1 TO 3
        ; Simulation: the third inspection succeeds. Replace with a real sensor.
        M98 PwaitUntil(#attempt == 3, 20, 5, "part missing", #ready)
        IF #ready == 1
            RETURN #attempt
        ENDIF
    ENDFOR
    RETURN 0
ENDFUNCTION

#Cell.Attempts = awaitPart()
M98 Passert(#Cell.Attempts == 3)
M98 PcompareExchange(#Cell.Station, 0, 1, #Coordinator.Claimed)
M98 Passert(#Coordinator.Claimed == 1)
; A competing worker cannot claim state 0 after the handoff.
M98 PcompareExchange(#Cell.Station, 0, 2, #Other.Claimed)
M98 Passert(#Other.Claimed == 0)
SWITCH #Cell.Station
CASE 1
    M98 PlogMessage("Station: part-ready -> processing")
    M98 PcompareExchange(#Cell.Station, 1, 3, #Coordinator.Completed)
DEFAULT
    M98 Passert(0, "Unexpected station state")
ENDSWITCH
M98 Passert(#Coordinator.Completed == 1)
M98 Passert(#Cell.Station == 3)
#Cell.SharedCount = 0
M98 PatomicAdd(#Cell.SharedCount, 1)
M98 Passert(#Cell.SharedCount == 1)
#Examples.AutomationPassed = 1

; Structured milestones; dry-run evidence never certifies a physical pick.
M98 PcycleEvent("gripped", 1, "demo-object", robot0, "dry-run")
M98 PcycleEvent("placed", 1, "demo-object", robot0, "dry-run")

; Checkpoint API example: dry-run produces no persistent physical operation.
M98 Pcheckpoint("approaching", 1, "demo-object", robot0, 0, "dry-run")

; Cooperating workers use the same resource name before entering a shared station.
M98 PresourceLock("demo_station", 1000)
M98 PresourceUnlock("demo_station")
