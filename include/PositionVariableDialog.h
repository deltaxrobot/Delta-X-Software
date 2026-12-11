#ifndef POSITIONVARIABLEDIALOG_H
#define POSITIONVARIABLEDIALOG_H

#include <QDialog>
#include <QVariant>
#include <QVector3D>

#include <functional>
#include <optional>

class QDoubleSpinBox;
class QLineEdit;

// Edits a named XYZ point. The caller saves it once the dialog is accepted.
class PositionVariableDialog final : public QDialog
{
    Q_OBJECT

public:
    // The robot position, or nothing when it is not known yet.
    using CurrentPosition = std::function<std::optional<QVector3D>()>;
    // The stored value of a variable, or an invalid QVariant.
    using Lookup = std::function<QVariant(const QString& name)>;

    PositionVariableDialog(const QString& lastName, CurrentPosition currentPosition, Lookup lookup,
                           QWidget* parent = nullptr);

    // The variable name with its leading '#'. Set once the dialog is accepted.
    QString name() const;
    QVector3D position() const;

private:
    void useCurrent();
    void load();
    void save();

    CurrentPosition m_currentPosition;
    Lookup m_lookup;
    QLineEdit* m_name = nullptr;
    QDoubleSpinBox* m_x = nullptr;
    QDoubleSpinBox* m_y = nullptr;
    QDoubleSpinBox* m_z = nullptr;
};

#endif // POSITIONVARIABLEDIALOG_H
