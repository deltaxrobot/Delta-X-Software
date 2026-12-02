#ifndef GSCRIPTVARIABLEINSPECTOR_H
#define GSCRIPTVARIABLEINSPECTOR_H

#include <QFrame>
#include <QTextCursor>
#include <QTimer>
#include <QVariant>
#include <functional>
#include "GScriptSyntax.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QTextEdit;

class GScriptVariableInspector : public QFrame
{
    Q_OBJECT

public:
    GScriptVariableInspector(const QString& project, QTextEdit* editor, QWidget* parent,
                             std::function<bool()> canEditSource = {});

    void inspect(const QString& name, bool mayBeLocal);
    void inspectNumber(const QTextCursor& number);
    void setLiveSpeedAccess(
        std::function<std::optional<GScriptSyntax::LiveSpeed>(const QTextCursor&)> read,
        std::function<bool(const QTextCursor&, quint64, double)> queue);

protected:
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void reload();
    void refresh();
    void updateActions();
    void apply();
    void stepBy(double amount);
    bool sourceEditable() const;

    const QString m_project;
    QTextEdit* const m_editor;
    std::function<bool()> m_canEditSource;
    std::function<std::optional<GScriptSyntax::LiveSpeed>(const QTextCursor&)> m_readLiveSpeed;
    std::function<bool(const QTextCursor&, quint64, double)> m_queueLiveSpeed;
    std::optional<GScriptSyntax::LiveSpeed> m_liveSpeed;
    QTextCursor m_number;
    QString m_name;
    QString m_initialText;
    QVariant m_value;
    QVariant m_persistent;
    bool m_mayBeLocal = false;
    bool m_conflict = false;
    bool m_applyingNumber = false;
    QTimer m_refreshTimer;
    QLabel* m_title;
    QLabel* m_description;
    QLabel* m_status;
    QWidget* m_knob;
    QLineEdit* m_input;
    QPushButton* m_reloadButton;
};

#endif
