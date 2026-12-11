#ifndef LENSCALIBRATIONDIALOG_H
#define LENSCALIBRATIONDIALOG_H

#include "CameraCalibration.h"
#include "LensCalibrationSampler.h"

#include <QDialog>

#include <functional>

class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;

// Takes chessboard views from the camera, solves the lens profile and hands
// it to the caller to apply. The caller feeds frames with showFrame().
class LensCalibrationDialog final : public QDialog
{
    Q_OBJECT

public:
    // Returns false when the camera or project changed and the profile must
    // not be applied any more; the dialog then closes without applying.
    using StillValid = std::function<bool()>;
    // Saves and applies the profile. Returns false when saving failed.
    using Apply = std::function<bool(const CameraCalibration::Profile&)>;

    // current is the profile in use, or nullptr when the lens has none.
    LensCalibrationDialog(const CameraCalibration::Profile* current, const cv::Mat& currentFrame,
                          StillValid stillValid, Apply apply, QWidget* parent = nullptr);

    void showFrame(const cv::Mat& frame);
    // The profile that was applied. Valid once the dialog was accepted.
    const CameraCalibration::Profile& appliedProfile() const { return m_applied; }

private:
    void capture();
    void calculate();
    void refreshSamples();

    StillValid m_stillValid;
    Apply m_apply;
    LensCalibrationSampler m_sampler;
    cv::Mat m_latestFrame;
    CameraCalibration::Profile m_applied;

    QSpinBox* m_columns = nullptr;
    QSpinBox* m_rows = nullptr;
    QDoubleSpinBox* m_squareSize = nullptr;
    QLabel* m_liveStatus = nullptr;
    QLabel* m_sampleStatus = nullptr;
    QPushButton* m_removeLast = nullptr;
    QPushButton* m_clear = nullptr;
    QPushButton* m_calculate = nullptr;
};

#endif // LENSCALIBRATIONDIALOG_H
