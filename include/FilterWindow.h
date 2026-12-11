#pragma once

#include "FilterWork.h"
#include <QDialog>
#include <array>

class ColorSampleView;
class QCheckBox;
class QLabel;
class QPushButton;
class QSlider;
class QSpinBox;
class QThread;
namespace Ui { class FilterWindow; }

class FilterWindow : public QDialog
{
    Q_OBJECT
public:
    explicit FilterWindow(QWidget* parent = nullptr, QString projectName = "project0");
    ~FilterWindow() override;
    void SetProfile(const QString& profile);
    void ResetDraft();
    void SetImage(cv::Mat image);
    void BeginCapture();
    void CaptureFailed(const QString& reason);
    void SetAvailable(bool available);
    void Commit();
    void RequestValue();

signals:
    void captureRequested();
    void filterChanged(QList<int> parameters, bool invert, int blurSize, ColorMask::ObjectSize size);
    void requestPreview(quint64 ticket, cv::Mat image, QList<int> parameters, bool invert, int blurSize,
                        ColorMask::ObjectSize size);
    void requestSample(quint64 ticket, cv::Mat image, QRect sample, int blur);

private:
    QString settingsKey() const;
    void loadSettings();
    QList<int> parameters() const;
    int blurSize() const;
    ColorMask::ObjectSize sizeFilter() const;
    bool sizeNeedsSample() const;
    void updatePreview();
    void refreshControls();
    void sampleColor(QRect box);

    Ui::FilterWindow* ui;
    QThread* m_thread = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_sizeSummary = nullptr;
    QCheckBox* m_matchSize = nullptr;
    QSpinBox* m_sizeTolerance = nullptr;
    QPushButton *m_capture = nullptr, *m_apply = nullptr;
    ColorSampleView *m_source = nullptr, *m_mask = nullptr;
    std::array<QSlider*, 6> m_sliders{};
    std::array<QLabel*, 6> m_values{};
    cv::Mat m_image;
    ColorMask::ObjectSize m_measuredSize;
    QString m_project, m_profile = QStringLiteral("detect0");
    int m_algorithm = FilterWork::THRESHOLD;
    quint64 m_previewTicket = 0, m_sampleTicket = 0;
    bool m_loading = false, m_capturing = false, m_sampling = false;
    bool m_hasMask = false, m_sampleUnclear = false, m_available = true, m_triedSize = false;
};
