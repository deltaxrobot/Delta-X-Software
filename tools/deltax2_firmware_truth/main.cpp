// Firmware-truth harness: runs the real Delta X 2 planner/stepper sources on the
// host with a libmaple timer model, and compares every command with the
// Delta X Software model (DeltaX2MotionModel).
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <random>
#include <string>
#include <vector>

#include "DeltaX2MotionModel.h"
#include "Motion.h"

Segment SegmentArray[200];
Vector<Segment> SegmentQueue;
HardwareTimer Timer3, Timer4;
HardwareSerial FeedbackPort;
MultiServoClass MultiServo;
EndStopsClass EndStops;
TemperatureClass Temperature;

static double g_now = 0.0;      // wall time for millis()
static double g_elapsed = 0.0;  // time since Stepper::Run() of the current move
static double g_lastStep = -1.0;

void pinMode(int, int) {}
int analogRead(int) { return 4095; }
uint32_t millis() { return static_cast<uint32_t>(g_now / 1000.0); }
void harnessWrite(int pin, bool value)
{
    if (value && (pin == THETA1_PULSE_PIN || pin == THETA2_PULSE_PIN || pin == THETA3_PULSE_PIN))
        g_lastStep = g_elapsed;
}

uint16_t HardwareTimer::setPeriod(uint32_t microseconds)
{
    // Verbatim logic of Arduino_STM32 cores/maple/HardwareTimer.cpp.
    const uint32_t MAX_RELOAD = (1 << 16) - 1;
    const uint32_t CYCLES_PER_MICROSECOND = 72;
    if (!microseconds) {
        setPrescaleFactor(1);
        setOverflow(1);
        return 1;
    }
    uint32_t period_cyc = microseconds * CYCLES_PER_MICROSECOND;
    uint16_t prescaler = (uint16_t)(period_cyc / MAX_RELOAD + 1);
    uint16_t overflow = (uint16_t)((period_cyc + (prescaler / 2)) / prescaler);
    setPrescaleFactor(prescaler);
    setOverflow(overflow);
    return overflow;
}

static void ExecuteStepISR() { Stepper.Isr_Execute_Velocity(); }
static void TurnPinISR() { Stepper.Isr_Turn_Pulse_Pin(); }

struct Truth
{
    bool moved = false;
    bool sawAlmostDone = false;
    uint32_t interrupts = 0;
    uint32_t okInterrupt = 0;
    double okUs = 0, endUs = 0, lastStepUs = 0, endPeriodUs = 0;
};

static Truth runTimer()
{
    Truth truth;
    g_elapsed = 0.0;
    g_lastStep = -1.0;
    while (Timer3.running) {
        g_now += Timer3.activePeriodUs();
        g_elapsed += Timer3.activePeriodUs();  // the active period elapses
        Timer3.update();                   // update event loads the preload
        Timer3.handler();                  // CC1 interrupt right after the update
        ++truth.interrupts;
        if (!truth.sawAlmostDone && Data.ActiveStatus == AlmostDone) {
            truth.sawAlmostDone = true;
            truth.okInterrupt = truth.interrupts;
            truth.okUs = g_elapsed;
        }
    }
    truth.endUs = g_elapsed;
    truth.lastStepUs = g_lastStep < 0 ? 0.0 : g_lastStep;
    truth.endPeriodUs = Timer3.activePeriodUs();
    if (!truth.sawAlmostDone)
        truth.okUs = truth.endUs;
    return truth;
}

static void mainLoopSettle()
{
    // GCodeExecute::CheckingActiveStatus after the move: Done -> Free.
    if (Data.ActiveStatus == Done || Data.ActiveStatus == AlmostDone)
        Data.ActiveStatus = Free;
}

struct Parsed
{
    char key = 0;
    int number = 0;
    float X = 98765, Y = 98765, Z = 98765, F = 98765, A = 98765, S = 98765, P = 98765, E = 98765;
};

static Parsed parse(const std::string& line)
{
    Parsed p;
    std::string code = line + " ", word;
    for (char ch : code) {
        if (ch != ' ') { word += ch; continue; }
        if (word.empty()) continue;
        const float value = (float)atof(word.c_str() + 1);
        switch (word[0]) {
        case 'G': case 'M': p.key = word[0]; p.number = (int)value; break;
        case 'X': p.X = value; break;
        case 'Y': p.Y = value; break;
        case 'Z': p.Z = value; break;
        case 'F': p.F = value; break;
        case 'A': p.A = value; break;
        case 'S': p.S = value; break;
        case 'P': p.P = value; break;
        case 'E': p.E = value; break;
        default: break;
        }
        word.clear();
    }
    return p;
}

// GCodeExecute::checkAndRunFunction for the commands the harness drives.
static Truth executeFirmware(const std::string& line)
{
    Parsed c = parse(line);
    FeedbackPort.last.clear();
    Truth truth;
    if (c.key == 'G' && (c.number == 0 || c.number == 1)) {
        if (c.F != 98765) Planner.SetVelocity(c.F);
        if (c.X == 98765) c.X = Data.ValueCurrentWhenNull.X;
        if (c.Y == 98765) c.Y = Data.ValueCurrentWhenNull.Y;
        if (c.Z == 98765) c.Z = Data.ValueCurrentWhenNull.Z;
        const float w = Data.AuxiliaryAxisPosition;
        Motion.G1(c.X, c.Y, c.Z, w);
        if (Timer3.running) {
            truth = runTimer();
            truth.moved = true;
        } else {
            truth.endPeriodUs = Timer3.activePeriodUs();  // nothing ran; the loaded period stays
        }
        mainLoopSettle();
    } else if (c.key == 'G' && c.number == 28) {
        Motion.G28();
        runTimer();
        mainLoopSettle();
    } else if (c.key == 'G' && c.number == 90) {
        Data.IsMoveWithTheAbsoluteCoordinates = true;  // Control::G90 without offset
        Data.ValueCurrentWhenNull = Data.CurrentPoint;
    } else if (c.key == 'G' && c.number == 91) {
        Data.IsMoveWithTheAbsoluteCoordinates = false;  // Control::G91
        Data.ValueCurrentWhenNull.X = 0;
        Data.ValueCurrentWhenNull.Y = 0;
        Data.ValueCurrentWhenNull.Z = 0;
    } else if (c.key == 'M' && c.number == 204) {
        Planner.SetAcceleration(c.A);
    } else if (c.key == 'M' && c.number == 205) {
        Planner.SetBeginEndVelocity(c.S);
    } else if (c.key == 'M' && c.number == 361) {
        if (c.P != 98765 && c.P >= 3) Data.MMPerLinearSegment = c.P;
    } else if (c.key == 'M' && c.number == 504) {
        Data.IsAlmostDone = (bool)c.E;
    }
    return truth;
}

int main(int argc, char** argv)
{
    const int count = argc > 1 ? atoi(argv[1]) : 20000;
    const unsigned seed = argc > 2 ? (unsigned)atoi(argv[2]) : 12345u;
    const char* goldenPath = argc > 3 ? argv[3] : nullptr;

    // setup() of Delta_Firmware.cpp (motion-related part)
    SegmentQueue.setStorage(SegmentArray);
    Data.init();
    Data.FeedbackSerial = &FeedbackPort;
    Tool.init();
    DeltaKinematics.init();
    Planner.init(&SegmentQueue);
    Stepper.init(&SegmentQueue);
    Motion.init();
    Timer3.attachInterrupt(TIMER_CH1, ExecuteStepISR);
    Timer4.attachInterrupt(TIMER_CH1, TurnPinISR);

    if (argc > 1 && std::string(argv[1]) == "--script") {
        // Replay explicit lines through the firmware sources only.
        for (int i = 2; i < argc; ++i) {
            const Truth t = executeFirmware(argv[i]);
            if (std::string(argv[i]).rfind("G01", 0) == 0)
                printf("%-30s moved=%d arrive=%.3f ms end=%.3f ms ok=%.3f ms\n", argv[i], t.moved, t.lastStepUs / 1000,
                       t.endUs / 1000, t.okUs / 1000);
        }
        return 0;
    }
    Delta::Motion::X2::FirmwareModel model;
    std::mt19937 rng(seed);
    auto uni = [&](double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng); };
    auto pick = [&](int n) { return (int)(rng() % (uint32_t)n); };

    FILE* golden = goldenPath ? fopen(goldenPath, "w") : nullptr;
    if (golden) {
        fprintf(golden, "# Delta X 2 firmware truth (Delta_Firmware deltax2 d1ba107) replayed on the host with a\n"
                        "# libmaple timer model. Every line is replayed in order; G01 lines carry\n"
                        "# moved|interrupts|feedbackInterrupt|okUs|lastStepUs|motionUs|endPeriodUs\n"
                        "# (feedbackInterrupt 0 = Ok printed at Done). Generated by the x2 firmware harness, seed %u.\n", seed);
    }

    std::vector<std::string> script{"G28", "M204 A7000", "M205 S40", "G01 X0 Y0 Z-350 F600"};
    char buffer[160];
    auto nextLine = [&](std::vector<std::string>& out) {
        const int kind = pick(100);
        if (kind < 35) {
            const double r = std::sqrt(uni(0, 1)) * 200.0, a = uni(0, 2 * M_PI);
            snprintf(buffer, sizeof buffer, "G01 X%.3f Y%.3f Z%.3f", r * cos(a), r * sin(a), uni(-455, -240));
        } else if (kind < 50) {
            snprintf(buffer, sizeof buffer, "G01 X%.3f Y%.3f Z%.3f",
                     Data.CurrentPoint.X + uni(-3, 3), Data.CurrentPoint.Y + uni(-3, 3), Data.CurrentPoint.Z + uni(-0.4, 0.4));
        } else if (kind < 62) {
            snprintf(buffer, sizeof buffer, "G01 Z%.3f", uni(-450, -250));
        } else if (kind < 68) {
            snprintf(buffer, sizeof buffer, "G01 X%.3f Y%.3f Z%.3f F%.1f",
                     uni(-150, 150), uni(-150, 150), uni(-440, -260), uni(5, 1200));
        } else if (kind < 72) {
            out.push_back("G91");
            snprintf(buffer, sizeof buffer, "G01 X%.3f Y%.3f Z%.3f", uni(-40, 40), uni(-40, 40), uni(-30, 30));
            out.push_back(buffer);
            snprintf(buffer, sizeof buffer, "G90");
        } else if (kind < 80) {
            snprintf(buffer, sizeof buffer, "G01 F%.1f", uni(5, 1200));
        } else if (kind < 86) {
            snprintf(buffer, sizeof buffer, "M204 A%.0f", uni(50, 40000));
        } else if (kind < 92) {
            snprintf(buffer, sizeof buffer, "M205 S%.1f", uni(5, 400));
        } else if (kind < 95) {
            snprintf(buffer, sizeof buffer, "M361 P%.1f", uni(2, 40));
        } else if (kind < 98) {
            snprintf(buffer, sizeof buffer, "M504 E%d", pick(4) == 0 ? 0 : 1);
        } else {
            snprintf(buffer, sizeof buffer, "G28");
        }
        out.push_back(buffer);
    };
    int compared = 0, moved = 0, failures = 0, capped = 0;
    double worst = 0.0;
    std::size_t executed = 0, skippedUnreachable = 0;
    for (std::size_t index = 0; index < script.size() || executed < (std::size_t)count; ++index) {
        if (index >= script.size())
            nextLine(script);
        const std::string line = script[index];
        ++executed;
        if (model.previewLine(line).status == Delta::Motion::X2::MoveStatus::Unreachable) {
            ++skippedUnreachable;  // the firmware ignores the IK result here (undefined angles)
            continue;
        }
        const Truth truth = executeFirmware(line);
        const auto timing = model.applyLine(line);
        const bool isMove = line.rfind("G01", 0) == 0;
        if (!isMove) {
            if (golden)
                fprintf(golden, "%s\n", line.c_str());
            if (line == "G28" && std::fabs(Timer3.activePeriodUs() - model.loadedTimerPeriodUs()) > 1e-9) {
                ++failures;
                printf("HOME PERIOD MISMATCH fw=%.6f model=%.6f\n", Timer3.activePeriodUs(), model.loadedTimerPeriodUs());
            }
            continue;
        }
        ++compared;
        const bool modelMoved = timing.status == Delta::Motion::X2::MoveStatus::Moved;
        bool ok = modelMoved == truth.moved && truth.endPeriodUs == timing.endPeriodUs;
        if (ok && truth.moved) {
            ++moved;
            const double d = std::max({std::fabs(truth.okUs - timing.okUs), std::fabs(truth.endUs - timing.motionUs),
                                       std::fabs(truth.lastStepUs - timing.lastStepUs),
                                       std::fabs(truth.endPeriodUs - timing.endPeriodUs)});
            worst = std::max(worst, d);
            ok = truth.interrupts == timing.totalInterrupts && d == 0.0 &&
                 (!truth.sawAlmostDone || truth.okInterrupt == timing.feedbackInterrupt);
            // Segments stretched by the step limit are the kinematics-sensitive cases.
            if (timing.totalInterrupts > 0) {
                const double planned = std::round(timing.distance / timing.velocity * 1e6 / 150.0);
                if (timing.totalInterrupts > planned + timing.segments) ++capped;
            }
        }
        const bool samePoint = Data.CurrentPoint.X == model.currentPoint().x &&
                               Data.CurrentPoint.Y == model.currentPoint().y &&
                               Data.CurrentPoint.Z == model.currentPoint().z;
        if (!ok || !samePoint) {
            ++failures;
            if (failures <= 15)
                printf("d=%.9f isrEq=%d okIsrEq=%d MISMATCH '%s' fwMoved=%d modelStatus=%d fw[isr=%u okIsr=%u ok=%.3f end=%.3f step=%.3f per=%.3f] "
                       "model[isr=%u okIsr=%u ok=%.3f end=%.3f step=%.3f per=%.3f] samePoint=%d\n",
                       std::max({std::fabs(truth.okUs - timing.okUs), std::fabs(truth.endUs - timing.motionUs), std::fabs(truth.lastStepUs - timing.lastStepUs), std::fabs(truth.endPeriodUs - timing.endPeriodUs)}),
                       truth.interrupts == timing.totalInterrupts, truth.okInterrupt == timing.feedbackInterrupt,
                       line.c_str(), truth.moved, (int)timing.status, truth.interrupts, truth.okInterrupt, truth.okUs,
                       truth.endUs, truth.lastStepUs, truth.endPeriodUs, timing.totalInterrupts, timing.feedbackInterrupt,
                       timing.okUs, timing.motionUs, timing.lastStepUs, timing.endPeriodUs, samePoint);
        }
        if (golden)
            fprintf(golden, "%s|%d|%u|%u|%.17g|%.17g|%.17g|%.17g\n", line.c_str(), truth.moved ? 1 : 0, truth.interrupts,
                    truth.sawAlmostDone ? truth.okInterrupt : 0u, truth.okUs, truth.lastStepUs, truth.endUs,
                    truth.endPeriodUs);
    }
    if (golden)
        fclose(golden);
    printf("skippedUnreachable=%zu ", skippedUnreachable);
    printf("commands=%zu G01=%d moved=%d stepLimited=%d failures=%d worstDiffUs=%.9f\n",
           script.size(), compared, moved, capped, failures, worst);
    return failures == 0 ? 0 : 1;
}
