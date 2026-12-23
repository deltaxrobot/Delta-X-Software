#pragma once

#include <QString>
#include <array>

// Step model of the Vision workspace: what each setup step reports and which
// step stops tracking from starting. It has no widget dependencies so the
// rules can be tested without opening the window.
namespace VisionWorkflow {

enum Step { Image, Parts, Calibration, Output, Run, StepCount };

enum class Level {
    Idle,      // nothing to report yet, or the step is optional
    Ok,        // the step is set up
    Attention  // the user has to act on this step
};

struct Inputs {
    bool sourceReady = false;   // a camera or test media can deliver frames
    bool liveCamera = false;    // frames come from a connected camera
    QString sourceName;         // camera name shown in the Image step
    QString fault;              // camera fault reported by the pipeline

    QString detectorIssue;       // detector setup belongs to Parts
    QString method;             // detection method of the job
    int partCount = -1;         // parts taught in a Multi-Tool job, -1 for other methods
    bool hasFrame = false;      // a processed frame is on screen
    int foundCount = 0;         // objects found in that frame

    bool calibrated = false;    // image to robot XY mapping is valid

    int trackingTarget = -1;    // tracking list that receives parts, -1 for none
    QString trackingName;
    bool needsBeltCalibration = false;

    bool editsAllowed = true;   // false while a program owns the cell
    bool tracking = false;
    bool trackingReady = false; // tracking is running with fresh data
    bool cameraMotion = false;  // belt travel is measured from the camera image
    bool preview = false;
};

struct StepState {
    Level level = Level::Idle;
    QString summary;
};

enum class Action { Start, Stop, SelectSource, OpenFile, GoToStep, Unavailable };

struct State {
    Action action = Action::Unavailable;
    QString actionLabel;
    QString actionHint;
    std::array<StepState, StepCount> steps;
    QString blocked;         // why tracking cannot start, empty when it can
    int blockedStep = -1;    // step that removes the block, -1 when no step does
    bool advisory = false;   // the block only means that tracking is not in use
    QString runDetail;       // longer text for the run status
};

QString title(int step);
State evaluate(const Inputs& in);

}
