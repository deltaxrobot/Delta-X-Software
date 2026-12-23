#include "VisionWorkflow.h"

#include <QtTest>

using namespace VisionWorkflow;

class VisionWorkflowTest : public QObject
{
    Q_OBJECT

private:
    // A job that is fully set up for conveyor tracking.
    static Inputs ready()
    {
        Inputs in;
        in.sourceReady = true;
        in.liveCamera = true;
        in.sourceName = QStringLiteral("Camera 1");
        in.method = QStringLiteral("Find Blobs");
        in.calibrated = true;
        in.trackingTarget = 0;
        in.trackingName = QStringLiteral("Tracking 1");
        return in;
    }

private slots:
    void readyJobCanStart()
    {
        const State state = evaluate(ready());
        QVERIFY(state.blocked.isEmpty());
        QCOMPARE(state.blockedStep, -1);
        QCOMPARE(state.steps[Image].level, Level::Ok);
        QCOMPARE(state.steps[Image].summary, QStringLiteral("Camera 1"));
        QCOMPARE(state.steps[Parts].level, Level::Ok);
        QCOMPARE(state.steps[Calibration].level, Level::Ok);
        QCOMPARE(state.steps[Output].level, Level::Ok);
        QCOMPARE(state.steps[Output].summary, QStringLiteral("Tracking 1"));
        QCOMPARE(state.steps[Run].level, Level::Idle);
        QCOMPARE(state.steps[Run].summary, QStringLiteral("Paused"));
    }

    void noCameraOnlyFlagsTheImageStep()
    {
        Inputs in;
        in.method = QStringLiteral("Find Blobs");
        const State state = evaluate(in);
        QCOMPARE(state.blockedStep, int(Image));
        QCOMPARE(state.blocked, QStringLiteral("Connect your camera in Devices"));
        QVERIFY(!state.advisory);
        QCOMPARE(state.steps[Image].level, Level::Attention);
        // Later steps cannot be judged without an image, so they stay quiet.
        QCOMPARE(state.steps[Parts].level, Level::Idle);
        QCOMPARE(state.steps[Calibration].level, Level::Idle);
        QCOMPARE(state.steps[Output].level, Level::Idle);
        QCOMPARE(state.steps[Run].summary, QStringLiteral("Offline"));
    }

    void testMediaIsPreviewOnly()
    {
        Inputs in = ready();
        in.liveCamera = false;
        const State state = evaluate(in);
        QCOMPARE(state.blockedStep, int(Image));
        QCOMPARE(state.blocked, QStringLiteral("Test media is preview only"));
        QCOMPARE(state.steps[Image].level, Level::Ok);
    }

    void toolbarMatchesSourceAndOwnership()
    {
        Inputs in;
        QCOMPARE(evaluate(in).action, Action::SelectSource);
        in.sourceReady = true;
        QCOMPARE(evaluate(in).action, Action::OpenFile);
        QCOMPARE(evaluate(in).actionLabel, QStringLiteral("Open file…"));
        in.editsAllowed = false;
        QCOMPARE(evaluate(in).action, Action::Unavailable);
        in = ready();
        QCOMPARE(evaluate(in).action, Action::Start);
        in.calibrated = false;
        QCOMPARE(evaluate(in).action, Action::GoToStep);
        in.editsAllowed = false;
        in.tracking = true;
        QCOMPARE(evaluate(in).action, Action::Stop);
    }

    void cameraFaultFlagsTheImageStep()
    {
        Inputs in = ready();
        in.fault = QStringLiteral("Frame timeout");
        QCOMPARE(evaluate(in).steps[Image].level, Level::Attention);
        QCOMPARE(evaluate(in).steps[Image].summary, QStringLiteral("Camera issue"));
    }

    void blockFollowsStepOrder()
    {
        // Nothing but the camera is set up: calibration comes before output.
        Inputs in = ready();
        in.calibrated = false;
        in.trackingTarget = -1;
        State state = evaluate(in);
        QCOMPARE(state.blockedStep, int(Calibration));
        QCOMPARE(state.steps[Calibration].level, Level::Attention);
        QVERIFY(!state.advisory);

        in.calibrated = true;
        state = evaluate(in);
        QCOMPARE(state.blockedStep, int(Output));

        in.trackingTarget = 0;
        in.needsBeltCalibration = true;
        state = evaluate(in);
        QCOMPARE(state.blockedStep, int(Output));
        QCOMPARE(state.steps[Output].level, Level::Attention);
        QVERIFY(!state.advisory);
    }

    void noTrackingListIsAValidTableSetup()
    {
        Inputs in = ready();
        in.trackingTarget = -1;
        const State state = evaluate(in);
        // The program can still read parts with detect(), so this is not a fault.
        QCOMPARE(state.steps[Output].level, Level::Idle);
        QCOMPARE(state.steps[Output].summary, QStringLiteral("Program reads parts"));
        QCOMPARE(state.blockedStep, int(Output));
        QVERIFY(state.advisory);
    }

    void programOwningTheCellHasNoStepToFix()
    {
        Inputs in = ready();
        in.editsAllowed = false;
        const State state = evaluate(in);
        QCOMPARE(state.blocked, QStringLiteral("A program is controlling the cell"));
        QCOMPARE(state.blockedStep, -1);
    }

    void partsSummary()
    {
        Inputs in = ready();
        in.hasFrame = true;
        in.foundCount = 4;
        QCOMPARE(evaluate(in).steps[Parts].summary, QStringLiteral("Find Blobs · 4 found"));

        in.method = QStringLiteral("Multi-Tool");
        in.partCount = 3;
        QCOMPARE(evaluate(in).steps[Parts].summary, QStringLiteral("Multi-Tool · 3 parts · 4 found"));
        in.partCount = 1;
        in.hasFrame = false;
        QCOMPARE(evaluate(in).steps[Parts].summary, QStringLiteral("Multi-Tool · 1 part"));

        in.partCount = 0;
        const State empty = evaluate(in);
        QCOMPARE(empty.steps[Parts].level, Level::Attention);
        QCOMPARE(empty.steps[Parts].summary, QStringLiteral("No parts set up"));
    }

    void runStatus()
    {
        Inputs in = ready();
        in.preview = true;
        State state = evaluate(in);
        QCOMPARE(state.steps[Run].summary, QStringLiteral("Not tracking"));
        QCOMPARE(state.runDetail, QStringLiteral("Detections are not sent to tracking"));

        in.preview = false;
        in.tracking = true;
        state = evaluate(in);
        QCOMPARE(state.steps[Run].level, Level::Attention);
        QCOMPARE(state.steps[Run].summary, QStringLiteral("Waiting for data"));
        QCOMPARE(state.runDetail, QStringLiteral("Waiting for detections and encoder"));

        in.cameraMotion = true;
        QCOMPARE(evaluate(in).runDetail, QStringLiteral("Waiting for consistent camera motion"));

        in.trackingReady = true;
        state = evaluate(in);
        QCOMPARE(state.steps[Run].level, Level::Ok);
        QCOMPARE(state.steps[Run].summary, QStringLiteral("Tracking"));
        QCOMPARE(state.runDetail, QStringLiteral("Tracking active · Tracking 1"));
    }

    void titles()
    {
        QCOMPARE(title(Image), QStringLiteral("Image"));
        QCOMPARE(title(Run), QStringLiteral("Run"));
        QVERIFY(title(StepCount).isEmpty());
    }
};

QTEST_APPLESS_MAIN(VisionWorkflowTest)
#include "tst_vision_workflow.moc"
