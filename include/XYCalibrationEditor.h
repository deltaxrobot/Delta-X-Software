#pragma once

#include "GeometryCheck.h"

#include <QObject>
#include <QPixmap>
#include <QPointF>
#include <QTransform>
#include <QVariantMap>
#include <array>
#include <functional>
#include <optional>

class HomographyImageView;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QWidget;

// The Calibrate XY editor: pick 4 (planar) or 2 (similarity) image points,
// enter or read their robot XY, optionally check one independent mark, and
// apply the mapping. It builds its widgets into the pane it is given and
// reaches the camera, the robot and the scene only through Host, so a test
// can drive it with fakes. Reading the robot position never moves the robot.
class XYCalibrationEditor : public QObject
{
    Q_OBJECT
public:
    struct Host
    {
        std::function<QString()> project;
        // Scene vision key and camera input epoch of the selected detector.
        std::function<QString()> sourceKey;
        std::function<quint64()> inputEpoch;
        // Camera edits allowed and no tracking running.
        std::function<bool()> editable;
        // A camera, a pipeline and an online backend exist, and editable() holds.
        std::function<bool()> inputReady;
        std::function<quint64()> pipelineRevision;
        std::function<bool()> previewRunning;
        std::function<void(bool)> setPreview;
        // Requests a calibration snapshot; returns its ticket.
        std::function<quint64()> captureImage;
        // Robot 1 is selected and connected.
        std::function<bool()> robotSelected;
        // The cell is ready and Robot 1 has no queued command, jog or pending reconnect.
        std::function<bool()> robotIdle;
        // Submits the position read; returns its request ID.
        std::function<quint64()> readPosition;
        std::function<QString()> cameraName;
        std::function<QString()> profile;
        // Stores and activates the mapping; false when it was refused.
        std::function<bool(const QTransform&, bool similarity, const QString& method, bool flip,
                           QSize size)>
            applyMapping;
        std::function<void(const QString&)> showMessage;
        std::function<void()> close;
    };

    static constexpr int CaptureTimeoutMs = 6500;
    static constexpr auto PositionOwner = "manual/calibrate-xy";

    XYCalibrationEditor(QWidget* pane, QComboBox* method, Host host);

    void captureImage();
    // Stops waiting for an image or a position and resumes the preview it paused.
    void shutDown();
    // Drops the frame and the draft after the detector input was rerouted.
    void clearImage();
    // Hands the preview pause to the caller, who resumes it once routing ends.
    bool takeResumePreview();
    QString frameSourceKey() const
    {
        return m_sourceKey;
    }
    quint64 frameEpoch() const
    {
        return m_epoch;
    }

public slots:
    void refresh();
    void robotSelectionChanged();
    void positionReply(const QString& owner, const QString& device, const QString& reply,
                       quint64 id);
    void imageReady(quint64 ticket, const QPixmap& frame);
    void imageFailed(quint64 ticket, const QString& reason);

private:
    bool similarity() const;
    int referenceCount() const
    {
        return similarity() ? 2 : 4;
    }
    bool inputAvailable() const;
    bool frameIsCurrent() const;
    void restorePreview();
    void selectReference(int index);
    void resetDraft();
    bool restoreInputs();
    void solveDraft();
    void showVerification(const QPointF& pixel);
    void refreshCheck();
    void apply();

    Host m_host;
    QComboBox* m_method = nullptr;
    QPushButton* m_record = nullptr;
    QLabel* m_position = nullptr;
    quint64 m_positionRequest = 0, m_editGeneration = 0, m_requestedGeneration = 0;
    QString m_targetKey;
    quint64 m_targetEpoch = 0;
    HomographyImageView* m_image = nullptr;
    QPushButton* m_capture = nullptr;
    QToolButton* m_verify = nullptr;
    QToolButton* m_clear = nullptr;
    QLabel* m_source = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_apply = nullptr;
    QCheckBox* m_flip = nullptr;
    QLabel* m_mapped = nullptr;
    QLabel* m_error = nullptr;
    QLabel* m_matrix = nullptr;
    QLineEdit *m_actualX = nullptr, *m_actualY = nullptr;
    QDoubleSpinBox* m_tolerance = nullptr;
    QString m_sourceKey, m_errorText;
    QVariantMap m_savedInputs;
    QString m_savedMatrix;
    bool m_open = true;
    bool m_restoredCheck = false;
    bool m_waiting = false, m_resumePreview = false, m_solved = false, m_applied = false;
    quint64 m_ticket = 0, m_epoch = 0, m_revision = 0, m_captureRevision = 0;
    int m_selected = 0;
    QTransform m_transform;
    std::optional<QPointF> m_checkPixel;
    GeometryCheck::Result m_check;
    std::array<QToolButton*, 4> m_rows{};
    std::array<QLabel*, 4> m_pixels{};
    std::array<QLineEdit*, 4> m_x{}, m_y{};
};
