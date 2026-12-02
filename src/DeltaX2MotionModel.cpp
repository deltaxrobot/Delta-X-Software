#include "DeltaX2MotionModel.h"

#include <cmath>
#include <cstdlib>
#include <vector>

// The firmware runs IEEE single precision without fused multiply-add. Keep the
// host compiler from contracting a * b + c so the planner sees the same values.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif

namespace Delta {
namespace Motion {
namespace X2 {
namespace {

constexpr double kTimeToUs = 1000000.0;                         // TIME_TO_US
const double kTimeToNumInt = 1000000.0 / kInterruptCycleMinUs;  // TIME_TO_NUMINT
constexpr double kDegToRad = 0.017453292519943295769236907684886;
constexpr double kRadToDeg = 57.295779513082320876798154814105;
const double kTan30 = 1 / std::sqrt(3.0);
const double kTan60 = std::sqrt(3.0);
constexpr double kSin30 = 0.5;
constexpr double kCos120 = -0.5;
const double kSin120 = std::sqrt(3.0) / 2;
constexpr std::uint32_t kMaxReload = (1u << 16) - 1;
constexpr float kStepNull = 65530.0f;
// timer_default_config() leaves ARR = 0xFFFF and PSC = 1 until the first move.
constexpr double kBootTimerPeriodUs = 65536.0 * 2.0 / kTimerCyclesPerMicrosecond;
constexpr int kSmoothStepOrder = 1;  // config.h: #define SMOOTHSTEP 1
// Replaying more interrupts than this (about 50 minutes of motion) only happens
// for degenerate feedrates such as F0; such moves are estimated at cruise rate.
constexpr std::uint64_t kMaxReplayedInterrupts = 20000000;

// Float to unsigned conversion as the Cortex-M3 soft-float helper does it:
// negative and NaN values become zero.
std::uint32_t toUnsigned(float value)
{
    if (!(value > 0.0f))
        return 0;
    if (value >= 4294967296.0f)
        return 0xFFFFFFFFu;
    return static_cast<std::uint32_t>(value);
}

std::uint16_t toUnsigned16(float value)
{
    return static_cast<std::uint16_t>(toUnsigned(value));
}

// The firmware's SmoothStep(x) macro does not parenthesise its argument, so
// SmoothStep(TimeCounter / T) expands to the left-to-right products below.
float smoothStep(float tc, float t)
{
    switch (kSmoothStepOrder) {
    case 0:
        return (tc / t);
    case 2:
        return (tc / t * tc / t * tc / t * (10 + tc / t * (6 * tc / t - 15)));
    case 3:
        return (tc / t * tc / t * tc / t * tc / t * (35 + tc / t * (tc / t * (70 - 20 * tc / t) - 84)));
    case 4:
        return (tc / t * tc / t * tc / t * tc / t * tc / t *
                (126 + tc / t * (tc / t * (540 + tc / t * (70 * tc / t - 315)) - 420)));
    case 1:
    default:
        return (tc / t * tc / t * (3 - 2 * tc / t));
    }
}

struct SegmentSteps
{
    std::uint32_t numberInterrupt = 0;
    std::uint16_t steps[3] = {0, 0, 0};
};

struct Ramp
{
    float beginEndIntCycle = kInterruptCycleMinUs;
    float timeUsForChangeVelocity = 0.0f;
    float fIncrease = 0.0f;
    std::uint32_t totalInterrupts = 0;
    std::uint32_t informInterrupt = 0;
    std::uint32_t accelerationUntil = 0;
    bool feedback = true;
};

// Stepper::Run() followed by Isr_Execute_Velocity() until UpdateMoveSegment()
// pauses the timer. The timer interval before interrupt k + 1 is the period
// written in interrupt k - 1 (ARPE preload), and the first interval is the
// period still loaded from the previous move.
void simulateInterrupts(const std::vector<SegmentSteps>& segments, const Ramp& ramp,
                        double firstPeriodUs, MoveTiming& out)
{
    float currentCycle = ramp.beginEndIntCycle;
    double preloadUs = timerPeriodUs(currentCycle);
    double activeUs = firstPeriodUs;
    double now = 0.0;

    std::uint32_t totalCounter = 0;
    std::uint32_t interruptCounter = 0;
    std::uint32_t counterWhenAccel = 0;
    float timeCounter = 0.0f;

    float nextStep[3] = {0.0f, 0.0f, 0.0f};
    float stepInterval[3] = {kStepNull, kStepNull, kStepNull};
    std::uint16_t remaining[3] = {0, 0, 0};
    std::size_t segmentIndex = 0;
    auto loadSegment = [&](const SegmentSteps& segment) {
        for (int i = 0; i < 3; ++i) {
            nextStep[i] = 0.0f;
            remaining[i] = segment.steps[i];
            stepInterval[i] = segment.steps[i] == 0
                ? kStepNull
                : static_cast<float>(segment.numberInterrupt) / segment.steps[i];
        }
        interruptCounter = 0;
    };
    loadSegment(segments.front());

    bool feedbackSeen = false;
    out.firstIntervalUs = firstPeriodUs;
    out.lastStepUs = 0.0;

    for (;;) {
        now += activeUs;       // update event: the loaded period elapsed
        activeUs = preloadUs;  // ARPE: the preload becomes the active period

        if (!feedbackSeen && ramp.feedback && totalCounter == ramp.informInterrupt) {
            feedbackSeen = true;
            out.okUs = now;
            out.feedbackInterrupt = totalCounter + 1;
        }

        ++interruptCounter;
        ++totalCounter;

        if (totalCounter <= ramp.accelerationUntil) {
            if (currentCycle > kInterruptCycleMinUs) {
                timeCounter = timeCounter + currentCycle;
                if (timeCounter > ramp.timeUsForChangeVelocity)
                    timeCounter = ramp.timeUsForChangeVelocity;
                currentCycle = ramp.beginEndIntCycle -
                    smoothStep(timeCounter, ramp.timeUsForChangeVelocity) * ramp.fIncrease;
                counterWhenAccel = totalCounter;
            }
        } else if (totalCounter >= ramp.totalInterrupts - counterWhenAccel - 2u) {
            if (currentCycle < ramp.beginEndIntCycle) {
                timeCounter = timeCounter - currentCycle;
                if (timeCounter < 0)
                    timeCounter = 0;
                currentCycle = ramp.beginEndIntCycle -
                    smoothStep(timeCounter, ramp.timeUsForChangeVelocity) * ramp.fIncrease;
            }
        }

        preloadUs = timerPeriodUs(currentCycle);  // ExecuteStepTimer.setPeriod(CurrentCycle)

        for (int i = 0; i < 3; ++i) {
            if (nextStep[i] >= static_cast<float>(interruptCounter))
                continue;
            nextStep[i] += stepInterval[i];
            if (remaining[i] != 0) {
                --remaining[i];
                out.lastStepUs = now;
            }
        }

        if (interruptCounter >= segments[segmentIndex].numberInterrupt) {
            if (++segmentIndex >= segments.size())
                break;
            loadSegment(segments[segmentIndex]);
        }
    }

    out.motionUs = now;
    out.endPeriodUs = activeUs;
    if (!feedbackSeen) {
        out.okUs = now;
        out.feedbackInterrupt = 0;
    }
}

float distanceBetween(const Point& a, const Point& b)
{
    // Tool::CalDistance2Point: pow(float, int) promotes to double.
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    float distance = static_cast<float>(std::sqrt(static_cast<double>(dx) * dx +
                                                  static_cast<double>(dy) * dy +
                                                  static_cast<double>(dz) * dz));
    if (distance < 0.2 && distance > -0.2)
        distance = 0;
    return distance;
}

Point pointInLine(const Point& current, const Point& desired, float t)
{
    Point point;
    point.x = current.x - ((current.x - desired.x) * t);
    point.y = current.y - ((current.y - desired.y) * t);
    point.z = current.z - ((current.z - desired.z) * t);
    return point;
}

bool isNull(float value)
{
    return value == kNullNumber;
}

} // namespace

double timerPeriodUs(float requestedMicroseconds)
{
    // HardwareTimer::setPeriod(uint32 microseconds) in the maple core.
    const std::uint32_t microseconds = toUnsigned(requestedMicroseconds);
    std::uint32_t prescaler = 1;
    std::uint32_t overflow = 1;
    if (microseconds != 0) {
        const std::uint32_t periodCycles = microseconds * kTimerCyclesPerMicrosecond;
        prescaler = static_cast<std::uint16_t>(periodCycles / kMaxReload + 1);
        overflow = static_cast<std::uint16_t>((periodCycles + (prescaler / 2)) / prescaler);
    }
    // The counter runs 0..ARR, so one period is (ARR + 1) prescaled ticks.
    return (static_cast<double>(overflow) + 1.0) * prescaler / kTimerCyclesPerMicrosecond;
}

double serialTransferUs(std::size_t bytes, int baudrate)
{
    if (baudrate <= 0)
        return 0.0;
    // 8N1: ten bit times per byte.
    return static_cast<double>(bytes) * 10.0 * 1000000.0 / baudrate;
}

FirmwareModel::FirmwareModel(const Geometry& geometry, const Settings& settings)
    : m_geometry(geometry)
    , m_settings(settings)
{
    // Data.* can only hold values the firmware setters accept.
    if (m_settings.velocity > kMaxVelocity)
        m_settings.velocity = kMaxVelocity;
    if (m_settings.acceleration > kMaxAcceleration)
        m_settings.acceleration = kMaxAcceleration;
    if (m_settings.mmPerLinearSegment < 3)
        m_settings.mmPerLinearSegment = 20.0f;
    m_planner.stepsPerDeg = static_cast<float>(m_geometry.stepsPer2Pi / 360.0);
    initKinematics();
    recalculateBeginEndIntCycle();
    recalculateTimeForChangeVelocity();
    // Motion::init() -> SetHomePosition(); the timer keeps its boot period.
    const JointAngles homeAngles{m_geometry.homeAngle, m_geometry.homeAngle, m_geometry.homeAngle};
    forwardKinematics(homeAngles, m_homePoint);
    m_currentPoint = m_homePoint;
    m_currentAngle = homeAngles;
    updateValueWhenNull();
    m_loadedPeriodUs = kBootTimerPeriodUs;
}

void FirmwareModel::home()
{
    // Planner::AddHomeSegment() clears the carried step error; the final homing
    // phase runs at 8 * HomingIntCycle and stays loaded when the timer pauses.
    const float timeForOneStep = 1 / (m_settings.movingHomeSpeed * m_planner.stepsPerDeg);
    const float homingIntCycle = static_cast<float>(timeForOneStep * kTimeToUs);
    for (float& error : m_planner.lastError)
        error = 0.0f;

    const JointAngles homeAngles{m_geometry.homeAngle, m_geometry.homeAngle, m_geometry.homeAngle};
    forwardKinematics(homeAngles, m_homePoint);
    m_currentPoint = m_homePoint;
    m_currentAngle = homeAngles;
    if (m_absolute)
        updateValueWhenNull();
    else
        m_valueWhenNull = Point();
    m_loadedPeriodUs = timerPeriodUs(homingIntCycle * 8);
    m_homed = true;
}

Point FirmwareModel::commandPosition() const
{
    if (!m_absolute)
        return {};
    if (!m_offsetEnabled)
        return m_currentPoint;
    return {m_currentPoint.x - m_offset.x, m_currentPoint.y - m_offset.y, m_currentPoint.z - m_offset.z};
}

void FirmwareModel::setVelocity(float velocity)
{
    if (m_settings.printerMode)
        velocity = velocity / 60;
    m_settings.velocity = velocity > kMaxVelocity ? kMaxVelocity : velocity;
    recalculateBeginEndIntCycle();
    recalculateTimeForChangeVelocity();
}

void FirmwareModel::setAcceleration(float acceleration)
{
    m_settings.acceleration = acceleration > kMaxAcceleration ? kMaxAcceleration : acceleration;
    recalculateTimeForChangeVelocity();
}

void FirmwareModel::setBeginEndVelocity(float velocity)
{
    m_settings.beginEndVelocity = velocity;
    recalculateBeginEndIntCycle();
    recalculateTimeForChangeVelocity();
}

void FirmwareModel::setLinearSegmentLength(float mm)
{
    if (mm >= 3)
        m_settings.mmPerLinearSegment = mm;
}

void FirmwareModel::setAlmostDoneFeedback(bool enabled)
{
    m_settings.almostDoneFeedback = enabled;
}

void FirmwareModel::setGeometry(const Geometry& geometry)
{
    m_geometry = geometry;
    m_planner.stepsPerDeg = static_cast<float>(m_geometry.stepsPer2Pi / 360.0);
    initKinematics();
}

void FirmwareModel::recalculateBeginEndIntCycle()
{
    m_planner.beginEndIntCycle =
        m_settings.velocity * kInterruptCycleMinUs / m_settings.beginEndVelocity;
    if (m_planner.beginEndIntCycle < kInterruptCycleMinUs)
        m_planner.beginEndIntCycle = kInterruptCycleMinUs;
}

void FirmwareModel::recalculateTimeForChangeVelocity()
{
    // Planner::RecalculateTimeForChangeVelocity(), including its float/double mix.
    Planner& p = m_planner;
    const float accelTime =
        (m_settings.velocity - m_settings.beginEndVelocity) / m_settings.acceleration;
    if (p.beginEndIntCycle > kInterruptCycleMinUs) {
        p.timeUsForChangeVelocity = static_cast<float>(accelTime * kTimeToUs);
        p.fIncrease = p.beginEndIntCycle - kInterruptCycleMinUs;

        const float a = p.fIncrease / p.timeUsForChangeVelocity;
        const std::uint32_t interruptForChangeVelocity = toUnsigned(std::round(
            std::log10(kInterruptCycleMinUs / p.beginEndIntCycle) / std::log10(1 - a)));
        const float valueBuffer = p.beginEndIntCycle - a * kNoticeTimeMs * 1000;

        if (valueBuffer < kInterruptCycleMinUs) {
            p.numberInterruptToInform = toUnsigned(
                (kNoticeTimeMs * 1000 - p.timeUsForChangeVelocity) / kInterruptCycleMinUs);
            p.numberInterruptToInform += interruptForChangeVelocity;
        } else {
            p.numberInterruptToInform = toUnsigned(
                std::round(std::log10(valueBuffer / p.beginEndIntCycle) / std::log10(1 - a)) - 1);
        }
    } else {
        p.timeUsForChangeVelocity = 0;
        p.fIncrease = 0;
        p.numberInterruptToInform = toUnsigned(kNoticeTimeMs * 1000 / kInterruptCycleMinUs);
    }
}

void FirmwareModel::initKinematics()
{
    Kinematics& k = m_kinematics;
    k.rePow2 = m_geometry.rdRe * m_geometry.rdRe;
    k.rfPow2 = m_geometry.rdRf * m_geometry.rdRf;
    k.y1Buffer = static_cast<float>(-0.5 * kTan30 * m_geometry.rdF);
    k.y0Buffer = static_cast<float>(0.5 * kTan30 * m_geometry.rdE);
    k.rfPow2MinusRePow2 = k.rfPow2 - k.rePow2;
}

bool FirmwareModel::forwardKinematics(const JointAngles& angles, Point& point) const
{
    const Geometry& g = m_geometry;
    const float theta1 = static_cast<float>(kDegToRad * angles.theta1);
    const float theta2 = static_cast<float>(kDegToRad * angles.theta2);
    const float theta3 = static_cast<float>(kDegToRad * angles.theta3);

    const float t = static_cast<float>((g.rdF - g.rdE) * kTan30 / 2.0);

    const float y1 = -(t + g.rdRf * std::cos(theta1));
    const float z1 = -g.rdRf * std::sin(theta1);

    const float y2 = static_cast<float>((t + g.rdRf * std::cos(theta2)) * kSin30);
    const float x2 = static_cast<float>(y2 * kTan60);
    const float z2 = -g.rdRf * std::sin(theta2);

    const float y3 = static_cast<float>((t + g.rdRf * std::cos(theta3)) * kSin30);
    const float x3 = static_cast<float>(-y3 * kTan60);
    const float z3 = -g.rdRf * std::sin(theta3);

    const float dnm = (y2 - y1) * x3 - (y3 - y1) * x2;

    const float w1 = y1 * y1 + z1 * z1;
    const float w2 = x2 * x2 + y2 * y2 + z2 * z2;
    const float w3 = x3 * x3 + y3 * y3 + z3 * z3;

    const float a1 = (z2 - z1) * (y3 - y1) - (z3 - z1) * (y2 - y1);
    const float b1 = static_cast<float>(-((w2 - w1) * (y3 - y1) - (w3 - w1) * (y2 - y1)) / 2.0);

    const float a2 = -(z2 - z1) * x3 + (z3 - z1) * x2;
    const float b2 = static_cast<float>(((w2 - w1) * x3 - (w3 - w1) * x2) / 2.0);

    const float a = a1 * a1 + a2 * a2 + dnm * dnm;
    const float b = 2 * (a1 * b1 + a2 * (b2 - y1 * dnm) - z1 * dnm * dnm);
    const float c = (b2 - y1 * dnm) * (b2 - y1 * dnm) + b1 * b1 +
        dnm * dnm * (z1 * z1 - m_kinematics.rePow2);

    const float d = b * b - static_cast<float>(4.0) * a * c;
    if (d < 0)
        return false;

    point.z = -static_cast<float>(0.5) * (b + std::sqrt(d)) / a;
    point.x = (a1 * point.z + b1) / dnm;
    point.y = (a2 * point.z + b2) / dnm;
    return true;
}

bool FirmwareModel::angleTheta(float x0, float y0, float z0, float& theta) const
{
    const Kinematics& k = m_kinematics;
    const float y1 = k.y1Buffer;
    y0 -= k.y0Buffer;

    const float a = static_cast<float>(
        (x0 * x0 + y0 * y0 + z0 * z0 + k.rfPow2MinusRePow2 - y1 * y1) / (2.0 * z0));
    const float b = (y1 - y0) / z0;

    const float d = -(a + b * y1) * (a + b * y1) + b * b * k.rfPow2 + k.rfPow2;
    if (d < 0)
        return false;

    const float yj = static_cast<float>((y1 - a * b - std::sqrt(d)) / (b * b + 1.0));
    const float zj = a + b * yj;

    theta = static_cast<float>(std::atan(-zj / (y1 - yj)) * kRadToDeg + ((yj > y1) ? 180.0 : 0.0));
    return true;
}

bool FirmwareModel::inverseKinematics(const Point& point, JointAngles& angles) const
{
    if (!angleTheta(point.x, point.y, point.z, angles.theta1))
        return false;
    if (!angleTheta(static_cast<float>(point.x * kCos120 + point.y * kSin120),
                    static_cast<float>(point.y * kCos120 - point.x * kSin120), point.z, angles.theta2))
        return false;
    if (!angleTheta(static_cast<float>(point.x * kCos120 - point.y * kSin120),
                    static_cast<float>(point.y * kCos120 + point.x * kSin120), point.z, angles.theta3))
        return false;
    return true;
}

void FirmwareModel::updateValueWhenNull()
{
    if (!m_absolute)
        return;
    if (m_offsetEnabled) {
        m_valueWhenNull.x = m_currentPoint.x - m_offset.x;
        m_valueWhenNull.y = m_currentPoint.y - m_offset.y;
        m_valueWhenNull.z = m_currentPoint.z - m_offset.z;
    } else {
        m_valueWhenNull = m_currentPoint;
    }
}

MoveTiming FirmwareModel::planLinear(const Point& target, bool commit)
{
    MoveTiming result;
    result.target = target;
    result.velocity = m_settings.velocity;
    result.firstIntervalUs = m_loadedPeriodUs;
    result.endPeriodUs = m_loadedPeriodUs;

    // Tool::CheckingDesiredPoint
    if (target.z < m_geometry.rdW - m_geometry.movingAreaZ ||
        std::sqrt(static_cast<double>(target.x) * target.x + static_cast<double>(target.y) * target.y) >
            m_geometry.movingAreaLargestDiameter) {
        result.status = MoveStatus::OutsideWorkspace;
        return result;
    }

    // Motion::LinearInterpolation
    const float distance = distanceBetween(m_currentPoint, target);
    result.distance = distance;
    if (distance < 0.2) {
        result.status = MoveStatus::NoMotion;
        return result;
    }

    JointAngles desiredAngle;
    if (!inverseKinematics(target, desiredAngle)) {
        result.status = MoveStatus::Unreachable;
        return result;
    }
    const float homeAngle = m_geometry.homeAngle;
    if (desiredAngle.theta1 < homeAngle || desiredAngle.theta2 < homeAngle || desiredAngle.theta3 < homeAngle ||
        desiredAngle.theta1 > 90 || desiredAngle.theta2 > 90 || desiredAngle.theta3 > 90) {
        result.status = MoveStatus::OutsideJointRange;
        return result;
    }

    std::uint16_t numberSegment = toUnsigned16(std::floor(distance / m_settings.mmPerLinearSegment));
    if (numberSegment < 1)
        numberSegment = 1;
    const float mmPerSegment = distance / numberSegment;

    // Planner::SetMovingParameter(lengthOfRoad, numberSegment)
    const float timeMove = mmPerSegment / m_settings.velocity;
    const std::uint32_t numberInterruptBuffer =
        toUnsigned(std::round(static_cast<float>(timeMove * kTimeToNumInt)));

    float lastError[3] = {m_planner.lastError[0], m_planner.lastError[1], m_planner.lastError[2]};
    std::vector<SegmentSteps> segments;
    segments.reserve(numberSegment);
    std::uint32_t totalNumberInterrupt = 0;

    auto upload = [&](const JointAngles& from, const JointAngles& to) {
        float offset[3] = {to.theta1 - from.theta1, to.theta2 - from.theta2, to.theta3 - from.theta3};
        SegmentSteps segment;
        segment.numberInterrupt = numberInterruptBuffer;
        for (int i = 0; i < 3; ++i) {
            // Planner::ChangeToStep with the carried rounding error.
            offset[i] -= lastError[i];
            const float offsetStep = offset[i] >= 0 ? offset[i] : -offset[i];
            segment.steps[i] = toUnsigned16(std::round(offsetStep * m_planner.stepsPerDeg));
            lastError[i] = (static_cast<float>(segment.steps[i]) / m_planner.stepsPerDeg) - offsetStep;
            if (offset[i] < 0)
                lastError[i] = -lastError[i];
            if (segment.steps[i] > segment.numberInterrupt)
                segment.numberInterrupt = segment.steps[i];
        }
        totalNumberInterrupt += segment.numberInterrupt;
        segments.push_back(segment);
    };

    JointAngles lastAngle = m_currentAngle;
    JointAngles currentAngle;  // keeps its last solution when an IK call fails, as on the MCU
    for (std::uint16_t i = 1; i < numberSegment; ++i) {
        const float t = static_cast<float>(i) / numberSegment;
        const Point point = pointInLine(m_currentPoint, target, t);
        inverseKinematics(point, currentAngle);
        upload(lastAngle, currentAngle);
        lastAngle = currentAngle;
    }
    upload(lastAngle, desiredAngle);

    // Planner::SetMovingParameter()
    Ramp ramp;
    ramp.beginEndIntCycle = m_planner.beginEndIntCycle;
    ramp.timeUsForChangeVelocity = m_planner.timeUsForChangeVelocity;
    ramp.fIncrease = m_planner.fIncrease;
    ramp.totalInterrupts = totalNumberInterrupt;
    ramp.informInterrupt = totalNumberInterrupt <= m_planner.numberInterruptToInform
        ? 0
        : totalNumberInterrupt - m_planner.numberInterruptToInform;
    ramp.accelerationUntil = totalNumberInterrupt / 2;
    ramp.feedback = m_settings.almostDoneFeedback;

    result.status = MoveStatus::Moved;
    result.segments = numberSegment;
    result.totalInterrupts = totalNumberInterrupt;
    std::uint64_t interruptsToReplay = 0;
    for (const SegmentSteps& segment : segments)
        interruptsToReplay += segment.numberInterrupt;
    if (interruptsToReplay > kMaxReplayedInterrupts) {
        const double us = static_cast<double>(interruptsToReplay) * timerPeriodUs(kInterruptCycleMinUs);
        result.motionUs = us;
        result.lastStepUs = us;
        result.okUs = us;
        result.endPeriodUs = timerPeriodUs(ramp.beginEndIntCycle);
    } else {
        simulateInterrupts(segments, ramp, m_loadedPeriodUs, result);
    }

    if (commit) {
        for (int i = 0; i < 3; ++i)
            m_planner.lastError[i] = lastError[i];
        m_currentPoint = target;
        m_currentAngle = desiredAngle;
        updateValueWhenNull();
        m_loadedPeriodUs = result.endPeriodUs;
    }
    return result;
}

MoveTiming FirmwareModel::moveTo(const Point& absoluteTarget)
{
    return planLinear(absoluteTarget, true);
}

MoveTiming FirmwareModel::estimateMoveTo(const Point& absoluteTarget) const
{
    FirmwareModel copy(*this);
    return copy.planLinear(absoluteTarget, false);
}

MoveTiming FirmwareModel::previewLine(const std::string& line) const
{
    FirmwareModel copy(*this);
    return copy.applyLine(line);
}

MoveTiming FirmwareModel::applyLine(const std::string& line)
{
    // GCodeExecute::getKeyValues: split on spaces, key = first character,
    // value = String::toFloat() of the rest.
    char mainKey = 0;
    float mainValue = 0.0f;
    float X = kNullNumber, Y = kNullNumber, Z = kNullNumber, E = kNullNumber, S = kNullNumber;
    float A = kNullNumber, F = kNullNumber, P = kNullNumber, R = kNullNumber;

    std::string word;
    const std::string code = line + " ";
    for (char ch : code) {
        if (ch == '\r' || ch == '\n')
            continue;
        if (ch != ' ') {
            word += ch;
            continue;
        }
        if (word.empty())
            continue;
        const char key = word[0];
        const float value = static_cast<float>(std::atof(word.c_str() + 1));
        switch (key) {
        case 'G':
        case 'M':
            mainKey = key;
            mainValue = value;
            break;
        case 'X': X = value; break;
        case 'Y': Y = value; break;
        case 'Z': Z = value; break;
        case 'E': E = value; break;
        case 'S': S = value; break;
        case 'A': A = value; break;
        case 'F': F = value; break;
        case 'P': P = value; break;
        case 'R': R = value; break;
        default: break;
        }
        word.clear();
    }

    MoveTiming notMotion;
    notMotion.status = MoveStatus::NotMotion;
    notMotion.velocity = m_settings.velocity;
    notMotion.firstIntervalUs = m_loadedPeriodUs;
    notMotion.endPeriodUs = m_loadedPeriodUs;
    const int commandNumber = static_cast<int>(mainValue);

    auto convertToPoint = [&](float x, float y, float z) {
        // Tool::ConvertToPoint
        if (!m_absolute) {
            x = x + m_currentPoint.x;
            y = y + m_currentPoint.y;
            z = z + m_currentPoint.z;
        } else if (m_offsetEnabled) {
            x += m_offset.x;
            y += m_offset.y;
            z += m_offset.z;
        }
        return Point{x, y, z};
    };

    if (mainKey == 'G') {
        switch (commandNumber) {
        case 0:
        case 1: {
            if (!isNull(F))
                setVelocity(F);
            if (isNull(X)) X = m_valueWhenNull.x;
            if (isNull(Y)) Y = m_valueWhenNull.y;
            if (isNull(Z)) Z = m_valueWhenNull.z;
            MoveTiming timing = planLinear(convertToPoint(X, Y, Z), true);
            // G1 with S in 0..255 runs M03, which sets Done and prints "Ok" now.
            if (commandNumber == 1 && S >= 0 && S <= 255)
                timing.okUs = 0.0;
            if (timing.status == MoveStatus::NoMotion)
                timing.okUs = 0.0;
            return timing;
        }
        case 2:
        case 3:
        case 5: {
            // Arcs and Bezier curves are not timed; keep the end point in sync.
            if (!isNull(F))
                setVelocity(F);
            if (isNull(X)) X = m_valueWhenNull.x;
            if (isNull(Y)) Y = m_valueWhenNull.y;
            const Point target = convertToPoint(X, Y, m_currentPoint.z);
            JointAngles angles;
            if (inverseKinematics(target, angles)) {
                m_currentPoint = target;
                m_currentAngle = angles;
                updateValueWhenNull();
            }
            return notMotion;
        }
        case 28:
            home();
            return notMotion;
        case 90:
            m_absolute = true;
            if (m_offsetEnabled) {
                // Control::G90 adds the offset (sic); keep firmware behaviour.
                m_valueWhenNull.x = m_currentPoint.x + m_offset.x;
                m_valueWhenNull.y = m_currentPoint.y + m_offset.y;
                m_valueWhenNull.z = m_currentPoint.z + m_offset.z;
            } else {
                m_valueWhenNull = m_currentPoint;
            }
            return notMotion;
        case 91:
            m_absolute = false;
            m_valueWhenNull = Point();
            return notMotion;
        default:
            if (!isNull(F) && commandNumber == 6)
                setVelocity(F);
            return notMotion;
        }
    }

    if (mainKey == 'M') {
        switch (commandNumber) {
        case 204:
            setAcceleration(A);  // a missing A arrives as NULL_NUMBER and clamps to 30000
            break;
        case 205:
            setBeginEndVelocity(S);
            break;
        case 206: {
            if (isNull(X)) X = m_offset.x;
            if (isNull(Y)) Y = m_offset.y;
            if (isNull(Z)) Z = m_offset.z;
            if (X == 0 && Y == 0 && Z == 0) {
                m_offsetEnabled = false;
                m_offset = Point();
                updateValueWhenNull();
                break;
            }
            if (Z > m_homePoint.z || Z < -m_geometry.movingAreaZ)
                break;
            if (std::sqrt(static_cast<double>(X) * X + static_cast<double>(Y) * Y) >
                m_geometry.movingAreaLargestDiameter)
                break;
            m_offset = Point{X, Y, Z};
            m_offsetEnabled = true;
            updateValueWhenNull();
            break;
        }
        case 360:
            if (E <= 5)  // USE_CUSTOM
                m_settings.printerMode = static_cast<int>(E) == 4;
            break;
        case 361:
            if (!isNull(P))
                setLinearSegmentLength(P);
            break;
        case 400: {
            if (A > 0 || A < -90)
                break;
            Geometry geometry = m_geometry;
            geometry.homeAngle = A;
            setGeometry(geometry);
            break;
        }
        case 401: {
            Geometry geometry = m_geometry;
            if (isNull(F)) F = m_geometry.rdF;
            if (isNull(R)) R = m_geometry.rdRf;
            if (isNull(E)) E = m_geometry.rdRe;
            if (isNull(P)) P = m_geometry.rdE;
            if (F > 1000 && R > 1000 && E > 1000 && P > 1000)
                break;
            if (F <= 1000) geometry.rdF = F;
            if (R <= 1000) geometry.rdRf = R;
            if (E <= 1000) geometry.rdRe = E;
            if (P <= 1000) geometry.rdE = P;
            setGeometry(geometry);
            break;
        }
        case 402:
            if (Z >= 0 && Z <= 1200) {
                Geometry geometry = m_geometry;
                geometry.movingAreaZ = Z;
                setGeometry(geometry);
            }
            break;
        case 403:
            if (R >= 0 && R <= 500) {
                Geometry geometry = m_geometry;
                geometry.movingAreaLargestDiameter = R;
                setGeometry(geometry);
            }
            break;
        case 504:
            setAlmostDoneFeedback(E != 0);
            break;
        default:
            break;
        }
    }
    notMotion.velocity = m_settings.velocity;
    return notMotion;
}

double FirmwareModel::estimateDistanceUs(float distance, const Settings& settings)
{
    if (!(distance >= 0.2f) || !std::isfinite(distance))
        return 0.0;

    const FirmwareModel model(Geometry(), settings);
    const Planner& planner = model.m_planner;
    const Settings& s = model.m_settings;
    if (!(s.velocity > 0.0f))
        return 0.0;
    // NumberSegment is a uint16 on the MCU; nothing in the cell comes close.
    if (distance / s.mmPerLinearSegment > 65535.0f)
        return static_cast<double>(distance) / s.velocity * 1e6;

    std::uint16_t numberSegment = toUnsigned16(std::floor(distance / s.mmPerLinearSegment));
    if (numberSegment < 1)
        numberSegment = 1;
    const float mmPerSegment = distance / numberSegment;
    const float timeMove = mmPerSegment / s.velocity;
    const std::uint32_t numberInterrupt =
        toUnsigned(std::round(static_cast<float>(timeMove * kTimeToNumInt)));

    if (static_cast<std::uint64_t>(numberInterrupt) * numberSegment > kMaxReplayedInterrupts)
        return static_cast<double>(numberInterrupt) * numberSegment * timerPeriodUs(kInterruptCycleMinUs);

    std::vector<SegmentSteps> segments(numberSegment);
    for (auto& segment : segments)
        segment.numberInterrupt = numberInterrupt;

    Ramp ramp;
    ramp.beginEndIntCycle = planner.beginEndIntCycle;
    ramp.timeUsForChangeVelocity = planner.timeUsForChangeVelocity;
    ramp.fIncrease = planner.fIncrease;
    ramp.totalInterrupts = numberInterrupt * numberSegment;
    ramp.informInterrupt = ramp.totalInterrupts <= planner.numberInterruptToInform
        ? 0
        : ramp.totalInterrupts - planner.numberInterruptToInform;
    ramp.accelerationUntil = ramp.totalInterrupts / 2;
    ramp.feedback = s.almostDoneFeedback;

    MoveTiming timing;
    // A previous move with the same settings ends with the begin/end period loaded.
    simulateInterrupts(segments, ramp, timerPeriodUs(planner.beginEndIntCycle), timing);
    return timing.motionUs;
}

} // namespace X2
} // namespace Motion
} // namespace Delta
