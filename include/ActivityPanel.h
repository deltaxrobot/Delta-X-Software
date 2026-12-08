#pragma once

#include "ActivityLog.h"
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QSplitter;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

class ActivityPanel : public QWidget
{
    Q_OBJECT
public:
    explicit ActivityPanel(QWidget* workspace, QWidget* parent = nullptr);
    ~ActivityPanel() override;
    void setProject(const QString& project);
signals:
    void navigate(ActivityEntry entry);
private:
    void append(const ActivityEntry& entry);
    void refresh();
    void updateHeader();
    void setExpanded(bool expanded);
    void openEntry(QTreeWidgetItem* item);
    bool matches(const ActivityEntry& entry) const;
    void followLatest();

    QSplitter* splitter;
    QWidget* history;
    QTreeWidget* list;
    QToolButton* toggle;
    QToolButton* summary;
    QToolButton* action;
    QToolButton* newer;
    QComboBox* scope;
    QCheckBox* errors;
    QComboBox* device;
    QString currentProject;
    QTreeWidgetItem* headline = nullptr;
    int unseen = 0;
};
