#pragma once

#include <QDir>
#include <QSet>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;

class YoloImageGallery final : public QWidget
{
    Q_OBJECT
public:
    explicit YoloImageGallery(const QDir& dataset, QWidget* parent);
    void setImages(const QStringList& names, const QSet<QString>& excluded, const QSet<QString>& trashed);
    void setAutoFilter(bool enabled, const QString& status);
    void appendImage(const QString& name);
    void setLabelingAvailable(bool enabled);
    void showTrash();
    void showCleanupResult(const QString& message);

signals:
    void autoFilterToggled(bool enabled);
    void labelRequested(const QString& name);
    void trashRequested(const QStringList& names, bool bulk);
    void trashRestoreRequested(const QStringList& names);
    void deleteRequested(const QStringList& names);
    void exclusionRequested(const QStringList& names, bool exclude);

private:
    enum View { Included, Excluded, Trash };
    QStringList visibleNames(bool selectedOnly) const;
    void populate();
    void addTile(const QString& name);
    void updateActions();
    QDir m_dataset;
    QStringList m_names;
    QSet<QString> m_excluded, m_trashed;
    QComboBox* m_filter;
    QListWidget* m_grid;
    QCheckBox* m_autoFilter;
    QLabel *m_count, *m_filterStatus, *m_cleanupStatus;
    QPushButton *m_action, *m_label, *m_delete, *m_bulk;
    bool m_labelingAvailable = true;
};
