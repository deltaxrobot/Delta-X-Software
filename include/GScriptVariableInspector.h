#ifndef GSCRIPTVARIABLEINSPECTOR_H
#define GSCRIPTVARIABLEINSPECTOR_H

#include <QFrame>
#include <QTimer>
#include <QVariant>

class QLabel;
class QLineEdit;
class QPushButton;

class GScriptVariableInspector : public QFrame
{
    Q_OBJECT

public:
    explicit GScriptVariableInspector(const QString& project, QWidget* viewport);

    void inspect(const QString& name, const QRect& anchor, bool mayBeLocal);

protected:
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void reload();
    void refresh();
    void updateActions();
    void apply();
    void stepBy(double amount);

    const QString m_project;
    QString m_name;
    QString m_initialText;
    QVariant m_value;
    QVariant m_persistent;
    QRect m_anchor;
    bool m_mayBeLocal = false;
    bool m_conflict = false;
    QTimer m_refreshTimer;
    QLabel* m_title;
    QLabel* m_description;
    QLabel* m_status;
    QWidget* m_knob;
    QLineEdit* m_input;
    QPushButton* m_applyButton;
    QPushButton* m_reloadButton;
};

#endif
