#pragma once

// Host-side replica of the Delta X 2 firmware motion timing.
//
// Source of truth: Delta_Firmware branch `deltax2` (commit d1ba107,
// STM32F103RC at 72 MHz, Arduino_STM32 "maple" core). The model follows the
// firmware step by step instead of approximating it:
//
//   * GCodeExecute: only F changes the speed of G0/G1. Acceleration comes from
//     M204 A, the begin/end velocity from M205 S. A, E and J on a G1 line are
//     ignored; S on a G1 line drives M03 and makes the firmware reply at once.
//   * Motion::LinearInterpolation: the line is split into floor(d / M361 P)
//     segments; each segment is solved with the firmware's float inverse
//     kinematics and converted to motor steps with the planner's carried
//     rounding error. A segment lasts max(round(t / 150 us), largest step
//     count) interrupts, so steep joint motion can stretch a move.
//   * Stepper::Isr_Execute_Velocity: the interrupt period ramps with the
//     firmware's SmoothStep(x) macro (expanded exactly as the preprocessor
//     does), uses unsigned arithmetic for the deceleration trigger, and raises
//     AlmostDone at the precomputed interrupt, which is when "Ok" is printed.
//   * HardwareTimer::setPeriod truncates to whole microseconds and quantises
//     to prescaler/reload values; the timer runs with ARPE, so a period written
//     in one interrupt governs the interval after the next update event.
//
// Times are measured from Stepper::Run() (the firmware starting the move).
// They exclude USB/serial transport and the MCU's own planning time.

#include <cstdint>
#include <string>

namespace Delta {
namespace Motion {
namespace X2 {

constexpr float kInterruptCycleMinUs = 150.0f;   // INTERRUPT_CYCLE_MIN
constexpr float kMaxVelocity = 900.0f;           // DEFAULT_MAX_VELOCITY, mm/s
constexpr float kMaxAcceleration = 30000.0f;     // DEFAULT_MAX_ACCELERATION, mm/s^2
constexpr int kNoticeTimeMs = 50;                // NOTICE_TIME_IS_ABOUT_TO_END
constexpr float kMinimumMoveDistance = 0.2f;     // LinearInterpolation threshold, mm
constexpr std::uint32_t kTimerCyclesPerMicrosecond = 72;
constexpr float kNullNumber = 98765.0f;          // NULL_NUMBER in GCodeExecute.h
constexpr int kDefaultBaudrate = 115200;

struct Point
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct JointAngles
{
    float theta1 = 0.0f;
    float theta2 = 0.0f;
    float theta3 = 0.0f;
};

// Geometry.h, DELTA_X_PULY_S (the model selected in the deltax2 config.h).
struct Geometry
{
    float rdF = 290.0f;
    float rdE = 106.7f;
    float rdRf = 120.0f;
    float rdRe = 340.5f;
    float rdW = 0.0f;
    float homeAngle = -33.472f;
    float stepsPer2Pi = 9600.0f;
    float movingAreaZ = 450.0f;
    float movingAreaLargestDiameter = 190.0f;
};

// Runtime values the firmware keeps in RAM after boot (Constants::init).
struct Settings
{
    float velocity = 600.0f;           // last F, mm/s
    float acceleration = 7000.0f;      // M204 A
    float beginEndVelocity = 40.0f;    // M205 S
    float mmPerLinearSegment = 20.0f;  // M361 P
    float movingHomeSpeed = 50.0f;     // deg/s, homing interrupt period
    bool almostDoneFeedback = true;    // M504 E
    bool printerMode = false;          // M360 E4: F is mm/min
};

enum class MoveStatus
{
    Moved,              // steps were generated
    NoMotion,           // shorter than 0.2 mm; the firmware replies without moving
    OutsideWorkspace,   // CheckingDesiredPoint rejects the target ("Unknown:")
    OutsideJointRange,  // CheckRotationAngle rejects the target ("Unknown:")
    Unreachable,        // inverse kinematics has no solution
    NotMotion           // the line is not a linear move
};

struct MoveTiming
{
    MoveStatus status = MoveStatus::NotMotion;
    float distance = 0.0f;              // firmware CalDistance2Point, mm
    std::uint16_t segments = 0;
    std::uint32_t totalInterrupts = 0;
    std::uint32_t feedbackInterrupt = 0; // 1-based interrupt that prints "Ok" (0: printed at Done)
    double firstIntervalUs = 0.0;       // timer period still loaded when the move starts
    double motionUs = 0.0;              // Run() -> final interrupt (firmware Done)
    double lastStepUs = 0.0;            // Run() -> last step pulse on any joint (arrival)
    double okUs = 0.0;                  // Run() -> interrupt whose state change prints "Ok"
    double endPeriodUs = 0.0;           // period left loaded in the timer when it pauses
    float velocity = 0.0f;              // Data.Velocity used for this move
    Point target;                       // absolute target (machine coordinates)
};

// Real period produced by HardwareTimer::setPeriod(requested) at 72 MHz.
double timerPeriodUs(float requestedMicroseconds);
// UART time for a command line of `bytes` bytes (including the newline), 8N1.
double serialTransferUs(std::size_t bytes, int baudrate = kDefaultBaudrate);

class FirmwareModel
{
public:
    // Starts in the power-on state: not homed, at the home pose, boot timer period.
    explicit FirmwareModel(const Geometry& geometry = Geometry(), const Settings& settings = Settings());

    // State changes mirroring firmware commands.
    void home();                               // G28
    void setVelocity(float velocity);          // F on G0/G1 (Planner::SetVelocity)
    void setAcceleration(float acceleration);  // M204 A
    void setBeginEndVelocity(float velocity);  // M205 S
    void setLinearSegmentLength(float mm);     // M361 P (ignored below 3 mm)
    void setAlmostDoneFeedback(bool enabled);  // M504 E
    void setGeometry(const Geometry& geometry);

    // Applies one command line exactly as GCodeExecute parses it. Lines the
    // model does not time return status NotMotion. G0/G1 lines update the
    // state only when the firmware accepts them.
    MoveTiming applyLine(const std::string& line);
    // Same as applyLine but leaves this model untouched.
    MoveTiming previewLine(const std::string& line) const;

    MoveTiming moveTo(const Point& absoluteTarget);            // commits
    MoveTiming estimateMoveTo(const Point& absoluteTarget) const;

    const Settings& settings() const { return m_settings; }
    const Geometry& geometry() const { return m_geometry; }
    Point currentPoint() const { return m_currentPoint; }
    Point commandPosition() const;
    Point homePosition() const { return m_homePoint; }
    bool isHomed() const { return m_homed; }
    bool absoluteMode() const { return m_absolute; }
    double loadedTimerPeriodUs() const { return m_loadedPeriodUs; }

    // Distance-only estimate: assumes the step limit never stretches a segment
    // and that the previous move used the same speed settings.
    static double estimateDistanceUs(float distance, const Settings& settings);

private:
    struct Planner
    {
        float stepsPerDeg = 0.0f;
        float beginEndIntCycle = kInterruptCycleMinUs;
        float timeUsForChangeVelocity = 0.0f;
        float fIncrease = 0.0f;
        std::uint32_t numberInterruptToInform = 0;
        float lastError[3] = {0.0f, 0.0f, 0.0f};
    };

    struct Kinematics
    {
        float rePow2 = 0.0f;
        float rfPow2 = 0.0f;
        float y1Buffer = 0.0f;
        float y0Buffer = 0.0f;
        float rfPow2MinusRePow2 = 0.0f;
    };

    void recalculateBeginEndIntCycle();
    void recalculateTimeForChangeVelocity();
    void initKinematics();
    bool forwardKinematics(const JointAngles& angles, Point& point) const;
    bool inverseKinematics(const Point& point, JointAngles& angles) const;
    bool angleTheta(float x0, float y0, float z0, float& theta) const;
    MoveTiming planLinear(const Point& absoluteTarget, bool commit);
    void updateValueWhenNull();

    Geometry m_geometry;
    Settings m_settings;
    Planner m_planner;
    Kinematics m_kinematics;
    Point m_currentPoint;
    Point m_homePoint;
    Point m_valueWhenNull;
    Point m_offset;
    JointAngles m_currentAngle;
    bool m_offsetEnabled = false;
    bool m_absolute = true;
    bool m_homed = false;
    double m_loadedPeriodUs = 0.0;
};

} // namespace X2
} // namespace Motion
} // namespace Delta
