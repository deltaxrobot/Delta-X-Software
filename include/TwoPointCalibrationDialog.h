#pragma once

#include "CalibrationMath.h"
#include <QDialog>
#include <array>
#include <optional>

class HomographyImageView;
class QCheckBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;

class TwoPointCalibrationDialog final : public QDialog
{
    Q_OBJECT
public:
    explicit TwoPointCalibrationDialog(const QString& source, bool flipImageY, QWidget* parent = nullptr);
    void beginCapture();
    void setCaptureError(const QString& reason);
    void setFrame(const QPixmap& frame);
    void setCaptureAvailable(bool available);
    QSize frameSize() const;
    const CalibrationMath::SimilarityResult& solution() const { return m_solution; }
    bool flipImageY() const;

signals:
    void captureRequested();

private:
    void clearDraft();
    void updateDraft();
    void positionEditors();
    void showVerification(const QPointF& pixel);
    std::optional<QPointF> coordinates(int index) const;

    HomographyImageView* m_image = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_capture = nullptr;
    QPushButton* m_clear = nullptr;
    QPushButton* m_apply = nullptr;
    QCheckBox* m_flip = nullptr;
    QToolButton* m_verify = nullptr;
    std::array<QFrame*, 2> m_editors{};
    std::array<QLabel*, 2> m_labels{};
    std::array<QLineEdit*, 2> m_x{}, m_y{};
    CalibrationMath::SimilarityResult m_solution;
    bool m_waiting = false;
    bool m_available = true;
    int m_selected = 0;
};
