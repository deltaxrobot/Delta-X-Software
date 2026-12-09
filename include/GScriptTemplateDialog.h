#ifndef GSCRIPTTEMPLATEDIALOG_H
#define GSCRIPTTEMPLATEDIALOG_H

#include "GScriptEditorSupport.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QSpinBox;

// Asks which G-Script starting point to generate: a vision worker, a robot
// pick worker or the tabletop color-sorting example.
class GScriptTemplateDialog final : public QDialog
{
    Q_OBJECT

public:
    enum class Template
    {
        Vision = 0,
        RobotPick = 1,
        Tabletop = 2,
    };

    explicit GScriptTemplateDialog(QWidget* parent = nullptr);

    Template chosenTemplate() const;
    GScriptRobotTemplateOptions robotOptions() const;
    // The program for the chosen template. The tabletop example reads from
    // detector; it is loaded from the application resources. Returns an empty
    // string and sets error when the example is missing.
    QString program(const QString& detector, QString* error = nullptr) const;

private:
    void updateFields();

    QLabel* m_explanation = nullptr;
    QFormLayout* m_form = nullptr;
    QComboBox* m_role = nullptr;
    QSpinBox* m_trackingId = nullptr;
    QSpinBox* m_loopDelay = nullptr;
    QSpinBox* m_robotId = nullptr;
    QSpinBox* m_typeFilter = nullptr;
    QDoubleSpinBox* m_minX = nullptr;
    QDoubleSpinBox* m_maxX = nullptr;
    QDoubleSpinBox* m_minY = nullptr;
    QDoubleSpinBox* m_maxY = nullptr;
    QCheckBox* m_vacuumFeedback = nullptr;
    QLineEdit* m_vacuumVariable = nullptr;
};

#endif // GSCRIPTTEMPLATEDIALOG_H
