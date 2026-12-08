#pragma once

#include <QImage>
#include <memory>

// One instance tracks one continuous sequence of processed frames from one camera.
class ConveyorCaptureSelector
{
public:
    struct Result {
        QImage selected;      // Original full-resolution frame; null when nothing should be saved.
        int visibleObjects = 0;
        bool geometryChanged = false;
        bool similarSkipped = false;
    };

    ConveyorCaptureSelector();
    ~ConveyorCaptureSelector();
    bool setEmptyReference(const QImage& frame);
    bool addEmptyReferenceSample(const QImage& frame);
    bool hasReference() const;
    Result observe(const QImage& frame);
    void setSkipSimilarViews(bool enabled);
    void clearTracks();       // Begin a new pass while keeping the learned empty belt.
    void reset();             // Discard both tracks and background after a source/geometry change.

private:
    bool skipSimilarViews = false;
    struct State;
    std::unique_ptr<State> state;
};
