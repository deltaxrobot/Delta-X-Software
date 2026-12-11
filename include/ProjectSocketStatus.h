#pragma once

#include <QStringList>
#include <QWidget>

class QLabel;
class QToolButton;

// Status-bar network state of the selected project: phone access and the
// socket server address.
class ProjectSocketStatus final : public QWidget
{
    Q_OBJECT
public:
    explicit ProjectSocketStatus(QWidget* parent = nullptr);
    void setEndpoint(const QString& address);
    // active and devices describe the selected project. otherProjects names
    // the other projects whose phone access is on, so it is never hidden.
    void setPhoneControl(bool active, int devices, const QStringList& otherProjects = {});

signals:
    void phoneControlRequested();

private:
    QToolButton* phone;
    QLabel* label;
    QToolButton* copy;
    QString endpoint;
};
