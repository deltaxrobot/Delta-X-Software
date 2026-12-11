#pragma once

#include <QDialog>
#include <QDir>
#include <QSet>
#include <QImage>
#include <QLockFile>
#include <QFutureWatcher>
#include <optional>
#include <memory>

class YoloImageGallery;
class DatasetImageFilter;
class DatasetCanvas;
class ConveyorLiveView;
class QComboBox;
class QCheckBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;

struct YoloPoseLabel
{
    int classId;
    QRectF box; // All coordinates are normalized to the stored image.
    QPointF head;
    QPointF tail;
};

class YoloDatasetDialog final : public QDialog
{
    Q_OBJECT
public:
    explicit YoloDatasetDialog(const QString& directory, QWidget* parent = nullptr);
    bool isReady() const { return m_startupError.isEmpty(); }
    QString errorString() const { return m_startupError; }
    void showCollection();
    void showGallery();
    QString nextDirectory() const { return m_nextDirectory; }
    void acceptCapture(const QImage& image);
    void captureFailed(const QString& message);
    void conveyorReferenceReady(const QImage& reference = {});
    void conveyorCaptureFailed(const QString& reason);
    void updateConveyorPreview(const QImage& image, int visibleObjects);
    bool acceptConveyorFrame(const QImage& image);
    bool skipSimilarConveyorViews() const;
    void conveyorSimilarViewSkipped();
    bool isConveyorWritePending() const { return m_conveyorSaving; }

signals:
    void captureRequested();
    void exportRequested(const QString& directory);
    void conveyorViewToggled(bool open);
    void conveyorReferenceRequested();
    void conveyorStarted(int fps);
    void conveyorStopped();
    void conveyorFrameStored();

protected:
    void done(int result) override;

private:
    void initializeDirectory();
    void refreshImageList(const QString& preferred = {});
    void changeTrash(const QStringList& names, bool moveToTrash, bool openTrash = false);
    void deleteTrashedImages(const QStringList& names);
    void refreshAfterCleanup();
    void changeExclusions(const QStringList& names, bool exclude);
    void resetAutoFilter();
    void scheduleAutoFilter();
    bool writeFilterSetting(const QString& key, const QVariant& value);
    void addClass();
    void openImage();
    void refreshLabels(int select = -1);
    void refreshControls();
    void beginBox(int replace = -1);
    void cancelDraft();
    void finishBox(const QRectF& box, const QPointF& head, const QPointF& tail);
    bool saveLabels(const QList<YoloPoseLabel>& labels, bool background = false);
    QString labelsPath() const;
    void updateImageTitle();
    QWidget* createConveyorPanel();
    void stopConveyor();
    void appendFrame(const QString& name, bool select);
    void selectFirstConveyorFrame();
    void updateConveyorCount();

    QDir m_dir;
    QLockFile m_lock;
    QString m_startupError, m_nextDirectory;
    QPushButton *m_labelTab, *m_folder, *m_previous, *m_next;
    QLabel *m_labelStep;
    QPushButton* m_galleryTab;
    YoloImageGallery* m_gallery;
    QStringList m_allImages;
    QSet<QString> m_excluded, m_trashed;
    std::shared_ptr<DatasetImageFilter> m_autoFilter;
    QFutureWatcher<QStringList> m_filterWorker;
    QStringList m_filterQueue;
    QSet<QString> m_kept;
    int m_filterGeneration = 0, m_runningGeneration = 0, m_autoExcluded = 0;
    bool m_filterEnabled = true, m_filterBusy = false;
    int m_reviewed = 0;
    DatasetCanvas* m_canvas;
    QComboBox* m_images;
    QComboBox* m_classes;
    QListWidget* m_objects;
    QLabel* m_status;
    QPushButton *m_capture, *m_export, *m_add, *m_redraw, *m_swap, *m_assign, *m_remove, *m_background, *m_cancel;
    QList<YoloPoseLabel> m_labels;
    int m_replace = -1;
    bool m_editable = false;
    bool m_waiting = false;
    enum class ConveyorState { Idle, Learning, Ready, Running };
    ConveyorState m_conveyorState = ConveyorState::Idle;
    QWidget* m_conveyorPanel;
    QPushButton *m_conveyorToggle, *m_conveyorLearn, *m_conveyorRun;
    QSpinBox* m_conveyorFps;
    QCheckBox* m_conveyorSimilar;
    ConveyorLiveView* m_conveyorPreview;
    QLabel *m_conveyorStatus, *m_conveyorCount;
    QFutureWatcher<QString> m_conveyorWriter;
    QString m_conveyorFile;
    std::optional<int> m_pendingClose;
    int m_conveyorSaved = 0;
    int m_similarSkipped = 0;
    bool m_conveyorSaving = false;
};
