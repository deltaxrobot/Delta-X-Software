#ifndef DETECTOR_TOOLS_DIALOG_H
#define DETECTOR_TOOLS_DIALOG_H

#include "DetectorTools.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QPixmap>
#include <QTimer>

#include <functional>

class ColorSampleView;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;

// The Detector Tools editor: the tools of a multi-tool detector profile, each
// sampled from a captured image, and the pick ROI. Nothing is stored here; the
// caller reads tools(), nextId() and pickRoi() after the dialog is accepted.
class DetectorToolsDialog : public QDialog
{
    Q_OBJECT

public:
    struct Host
    {
        // Whether the camera, profile and detector the editor opened for are
        // still in place. Every action is disabled while this is false.
        std::function<bool()> available;
        // The image outline of a pick ROI given in work millimetres; empty when
        // it cannot be mapped.
        std::function<QPolygonF(const QRectF&)> pickRoiPixels;
        // Asks the camera for one calibration image and returns the request ID
        // that imageReady() or imageFailed() will carry.
        std::function<quint64()> captureImage;
    };

    static constexpr int CaptureTimeoutMs = 6500;

    DetectorToolsDialog(const QString& profile, QVector<DetectorTools::Tool> tools, int nextId,
                        const QRectF& pickRoi, Host host, QWidget* parent = nullptr);

    QVector<DetectorTools::Tool> tools() const
    {
        return m_draft;
    }
    int nextId() const
    {
        return m_nextId;
    }
    // The pick ROI in work millimetres; empty when the ROI is off.
    QRectF pickRoi() const;
    // Whether the tools can be saved now: every enabled tool is complete and
    // nothing is running.
    bool canSave() const;

public slots:
    void takeImage();
    void imageReady(quint64 request, const QPixmap& frame);
    void imageFailed(quint64 request, const QString& reason);

private:
    bool busy() const;
    bool ready() const;
    void refresh();
    void choose(int row);
    void rebuild(int row);
    void edit();
    void failure(const QString& reason);
    void showTestResult();
    void showGuide();
    QString itemText(const DetectorTools::Tool& tool) const;

    Host m_host;
    QVector<DetectorTools::Tool> m_draft;
    int m_nextId = 1;

    QPushButton* m_capture = nullptr;
    QPushButton* m_sample = nullptr;
    QPushButton* m_test = nullptr;
    QCheckBox* m_roiEnabled = nullptr;
    QDoubleSpinBox* m_minX = nullptr;
    QDoubleSpinBox* m_maxX = nullptr;
    QDoubleSpinBox* m_minY = nullptr;
    QDoubleSpinBox* m_maxY = nullptr;
    ColorSampleView* m_view = nullptr;
    QListWidget* m_list = nullptr;
    QPushButton* m_add = nullptr;
    QPushButton* m_remove = nullptr;
    QFormLayout* m_form = nullptr;
    QCheckBox* m_enabled = nullptr;
    QLineEdit* m_name = nullptr;
    QComboBox* m_method = nullptr;
    QSpinBox* m_tolerance = nullptr;
    QSpinBox* m_threshold = nullptr;
    QCheckBox* m_dark = nullptr;
    QSpinBox* m_minRadius = nullptr;
    QSpinBox* m_maxRadius = nullptr;
    QSpinBox* m_edge = nullptr;
    QSpinBox* m_votes = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_save = nullptr;

    cv::Mat m_image;
    QPixmap m_pictured;
    quint64 m_request = 0;
    int m_activeRow = -1;
    bool m_loading = false;
    QTimer m_timeout;
    QFutureWatcher<DetectorTools::Tool> m_sampler;
    QFutureWatcher<DetectorTools::Result> m_tester;
};

#endif
