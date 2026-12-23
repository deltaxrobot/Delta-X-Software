#include "VisionWorkflow.h"

#include <QCoreApplication>

namespace VisionWorkflow {
namespace {

QString text(const char* source, int n = -1)
{
    return QCoreApplication::translate("VisionWorkflow", source, nullptr, n);
}

}

QString title(int step)
{
    switch (step) {
    case Image: return text("Image");
    case Parts: return text("Parts");
    case Calibration: return text("Calibration");
    case Output: return text("Output");
    case Run: return text("Run");
    default: return {};
    }
}

State evaluate(const Inputs& in)
{
    State state;
    const bool testMedia = in.sourceReady && !in.liveCamera;

    auto& image = state.steps[Image];
    if (!in.fault.isEmpty()) {
        image = {Level::Attention, text("Camera issue")};
    } else if (!in.sourceReady) {
        image = {Level::Attention, text("No camera connected")};
    } else if (testMedia) {
        image = {Level::Ok, text("Test media · preview only")};
    } else {
        image = {Level::Ok, in.sourceName.isEmpty() ? text("Camera connected") : in.sourceName};
    }

    auto& parts = state.steps[Parts];
    if (!in.detectorIssue.isEmpty()) {
        parts = {Level::Attention, in.detectorIssue};
    } else if (in.partCount == 0) {
        parts = {Level::Attention, text("No parts set up")};
    } else {
        QString summary = in.method;
        if (in.partCount > 0)
            summary += QStringLiteral(" · ") + (in.partCount == 1 ? text("1 part")
                                                                 : text("%n parts", in.partCount));
        if (in.hasFrame)
            summary += QStringLiteral(" · ") + text("%n found", in.foundCount);
        parts = {in.sourceReady ? Level::Ok : Level::Idle, summary};
    }

    auto& calibration = state.steps[Calibration];
    if (in.calibrated)
        calibration = {Level::Ok, text("Calibrated")};
    else
        calibration = {in.sourceReady ? Level::Attention : Level::Idle, text("Not calibrated")};

    auto& output = state.steps[Output];
    if (in.trackingTarget < 0)
        output = {Level::Idle, text("Program reads parts")};
    else if (in.needsBeltCalibration)
        output = {Level::Attention, text("%1 · belt not calibrated").arg(in.trackingName)};
    else
        output = {Level::Ok, in.trackingName};

    // The first unmet requirement, in step order, is the one reported.
    if (!in.liveCamera) {
        state.blocked = testMedia ? text("Test media is preview only")
                                  : text("Connect your camera in Devices");
        state.blockedStep = Image;
    } else if (!in.detectorIssue.isEmpty()) {
        state.blocked = in.detectorIssue;
        state.blockedStep = Parts;
    } else if (!in.calibrated) {
        state.blocked = text("Calibrate the camera before tracking");
        state.blockedStep = Calibration;
    } else if (in.trackingTarget < 0) {
        state.blocked = text("Choose a tracking list to track moving parts");
        state.blockedStep = Output;
        state.advisory = true;
    } else if (in.needsBeltCalibration) {
        state.blocked = text("Recalibrate the belt for this encoder");
        state.blockedStep = Output;
    } else if (!in.editsAllowed) {
        state.blocked = text("A program is controlling the cell");
    }

    // A file is a preview source. Never start tracking or switch away from a
    // camera just because the operator wants to browse available sources.
    if (in.tracking) {
        state.action = Action::Stop;
        state.actionLabel = text("Stop tracking");
        state.actionHint = text("Stop sending detections to the tracking list.");
    } else if (!in.editsAllowed) {
        state.actionLabel = text("Start tracking");
        state.actionHint = text("A program is controlling the cell");
    } else if (state.blockedStep == Image) {
        state.action = testMedia ? Action::OpenFile : Action::SelectSource;
        state.actionLabel = testMedia ? text("Open file…") : text("Select source");
        state.actionHint = testMedia ? text("Preview images or a video without tracking.")
                                     : text("Choose a camera or test media.");
    } else if (state.blockedStep >= 0) {
        state.action = Action::GoToStep;
        state.actionLabel = text("Go to %1").arg(title(state.blockedStep));
        state.actionHint = state.blocked;
    } else if (state.blocked.isEmpty()) {
        state.action = Action::Start;
        state.actionLabel = text("Start tracking");
        state.actionHint = text("Send detections to the selected tracking list.");
    }

    auto& run = state.steps[Run];
    if (in.tracking) {
        if (in.trackingReady) {
            run = {Level::Ok, text("Tracking")};
            state.runDetail = text("Tracking active · %1").arg(in.trackingName);
        } else {
            run = {Level::Attention, text("Waiting for data")};
            state.runDetail = in.cameraMotion ? text("Waiting for consistent camera motion")
                                              : text("Waiting for detections and encoder");
        }
    } else {
        run = {Level::Idle, in.preview ? text("Not tracking")
                          : in.sourceReady ? text("Paused") : text("Offline")};
        state.runDetail = state.blocked.isEmpty() && in.preview ? text("Detections are not sent to tracking")
                                                                : state.blocked;
    }
    return state;
}

}
