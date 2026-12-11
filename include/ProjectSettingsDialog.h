#pragma once

#include <QDialog>
#include <QVector>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QSpinBox;

class ProjectSettingsDialog final : public QDialog {
public:
    using Choices = QVector<QPair<QString, QString>>; // Label, stable value.
    struct Values {
        QString startupRobot, defaultRobot, zoom, address;
        bool compact = false, showIds = false, filesVisible = false;
        int port = 8844;
        bool operator==(const Values& other) const;
    };
    struct Context {
        QString project, endpoint;
        Choices devices, robots, targets, addresses;
        QStringList zooms;
        bool editableTarget = true, lan = false;
    };

    ProjectSettingsDialog(const Context&, const Values&, QWidget* parent = nullptr);
    Values values() const;
    const QString& requestedDevice() const { return deviceToOpen; }

private:
    QString deviceToOpen;
    QComboBox *startup, *density, *target, *zoom, *address;
    QCheckBox *showIds, *files;
    QSpinBox* port;
};
