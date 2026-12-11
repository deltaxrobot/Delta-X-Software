#pragma once

#include <QTransform>
#include <QVariantMap>
#include <QWidget>
#include <array>

class QComboBox;
class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;

class FrameTransformEditor final : public QWidget
{
    Q_OBJECT
public:
    explicit FrameTransformEditor(QWidget* parent = nullptr);
signals:
    void saveRequested(QString name, QTransform transform, QVariantMap details);
private:
    void evaluate();
    QComboBox* method;
    QCheckBox* reflect;
    QLineEdit *name, *source, *target, *sourceUnit, *targetUnit;
    std::array<QLabel*, 5> rowLabels;
    std::array<std::array<QLineEdit*, 4>, 5> pairs;
    QDoubleSpinBox* tolerance;
    QLabel* status;
    QPushButton* save;
    QTransform transform;
    QVariantMap details;
};
