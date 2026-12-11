#include "YoloDatasetDialog.h"
#include "YoloImageGallery.h"
#include "UiTheme.h"
#include <QScrollArea>
#include "DatasetImageFilter.h"
#include <QSettings>
#include "YoloTrainingKit.h"
#include <QMessageBox>

#include <QButtonGroup>
#include <QFileDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QFile>
#include <QHBoxLayout>
#include <QImageReader>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>
#include <QUuid>
#include <QWheelEvent>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>
#include <functional>

namespace {
QScrollArea* inspectorScroll(QWidget* content, const QString& name)
{
    auto* scroll = new QScrollArea;
    scroll->setAccessibleName(name);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(content);
    scroll->setMinimumWidth(248);
    scroll->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    return scroll;
}

QString frameName()
{
    return QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz")
        + "-" + QUuid::createUuid().toString(QUuid::Id128).left(8) + ".png";
}

QString writeFrame(const QString& path, const QImage& image)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit())
        return file.errorString();
    return {};
}

bool writeAtomic(const QString& path, const QByteArray& bytes, QString& error)
{
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit())
        return true;
    error = file.errorString();
    return false;
}

bool readLabel(const QByteArray& line, int classCount, YoloPoseLabel& label)
{
    const auto fields = line.simplified().split(' ');
    if (fields.size() != 11)
        return false;
    bool ok;
    label.classId = fields[0].toInt(&ok);
    if (!ok || label.classId < 0 || label.classId >= classCount)
        return false;
    double values[10];
    for (int i = 0; i < 10; ++i) {
        values[i] = fields[i + 1].toDouble(&ok);
        if (!ok || !std::isfinite(values[i]) || values[i] < 0 ||
            (i == 6 || i == 9 ? values[i] != 2 : values[i] > 1))
            return false;
    }
    label.box = QRectF(values[0] - values[2] / 2, values[1] - values[3] / 2, values[2], values[3]);
    label.head = {values[4], values[5]};
    label.tail = {values[7], values[8]};
    // Allow rounding at a box edge in text exported by another labeler.
    const auto bounds = label.box.adjusted(-0.00001, -0.00001, 0.00001, 0.00001);
    return !label.box.isEmpty() && QRectF(-0.00001, -0.00001, 1.00002, 1.00002).contains(label.box)
        && bounds.contains(label.head) && bounds.contains(label.tail) && label.head != label.tail;
}
}

class DatasetCanvas final : public QWidget
{
public:
    enum Stage { Idle, Box, Head, Tail };
    Stage stage = Idle;
    QImage image;
    QList<YoloPoseLabel> labels;
    int selection = -1;
    std::function<void(const QString&)> hint;
    std::function<void(QRectF, QPointF, QPointF)> complete;

    explicit DatasetCanvas(QWidget* parent) : QWidget(parent)
    {
        setMinimumSize(320, 220);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMouseTracking(true);
        setToolTip(tr("Scroll to zoom. Drag with the middle mouse button to pan. Double-click to fit."));
    }

    void resetView() { zoom = 1; offset = {}; update(); }
    void start(Stage next) {
        stage = next;
        dragging = false;
        draft = {};
        setCursor(next == Idle ? Qt::ArrowCursor : Qt::CrossCursor);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(28, 32, 37));
        if (image.isNull()) {
            p.setPen(QColor(205, 211, 217));
            p.drawText(rect(), Qt::AlignCenter, tr("Open Collect to capture your first image."));
            return;
        }
        const auto area = imageRect();
        p.drawImage(area, image);
        p.setClipRect(area);
        p.setRenderHint(QPainter::Antialiasing);
        const auto pixel = [area](QPointF a) {
            return area.topLeft() + QPointF(a.x() * area.width(), a.y() * area.height());
        };
        auto outline = [&](QRectF box) {
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(pixel(box.topLeft()), pixel(box.bottomRight())));
        };
        auto marker = [&](QPointF point, QChar text, QColor color) {
            const auto at = pixel(point);
            p.setPen(QPen(Qt::black, 1));
            p.setBrush(color);
            p.drawEllipse(at, 8, 8);
            p.drawText(QRectF(at.x() - 8, at.y() - 8, 16, 16), Qt::AlignCenter, QString(text));
        };
        const QColor headColor(126, 239, 202), tailColor(255, 196, 103);
        for (int i = 0; i < labels.size(); ++i) {
            const auto& label = labels[i];
            p.setPen(QPen(i == selection ? Qt::white : QColor(93, 203, 250), i == selection ? 2 : 1));
            outline(label.box);
            p.drawLine(pixel(label.tail), pixel(label.head));
            marker(label.head, 'H', headColor);
            marker(label.tail, 'T', tailColor);
        }
        if (stage == Head || stage == Tail || dragging) {
            p.setPen(QPen(Qt::white, 2, Qt::DashLine));
            outline(draft);
            if (stage == Tail)
                marker(head, 'H', headColor);
        }
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (image.isNull()) return;
        if (e->button() == Qt::MiddleButton) {
            panStart = e->position();
            panning = true;
            return;
        }
        if (e->button() != Qt::LeftButton || stage == Idle || !imageRect().contains(e->position()))
            return;
        const auto pt = normalized(e->position());
        if (stage == Box) {
            anchor = pt;
            draft = QRectF(pt, pt);
            dragging = true;
        } else if (!draft.contains(pt)) {
            hint(tr("Click inside the box."));
        } else if (stage == Head) {
            head = pt;
            stage = Tail;
            hint(tr("Click the tail of the same part."));
        } else {
            const auto delta = pt - head;
            if (std::hypot(delta.x() * image.width(), delta.y() * image.height()) < 2)
                hint(tr("Head and tail must be distinct. Click the tail."));
            else
                complete(draft, head, pt);
        }
        update();
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (panning) {
            offset += e->position() - panStart;
            panStart = e->position();
            constrainPan();
        } else if (dragging) {
            draft = QRectF(anchor, normalized(e->position())).normalized();
        } else {
            return;
        }
        update();
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::MiddleButton) { panning = false; return; }
        if (!dragging || e->button() != Qt::LeftButton) return;
        dragging = false;
        draft = QRectF(anchor, normalized(e->position())).normalized();
        if (draft.width() * image.width() >= 2 && draft.height() * image.height() >= 2) {
            stage = Head;
            hint(tr("Click the head of the part."));
        } else {
            hint(tr("Drag a box around the whole part."));
        }
        update();
    }

    void mouseDoubleClickEvent(QMouseEvent* e) override
    {
        // Double clicks during labeling are two annotation clicks, never a view change.
        if (stage == Idle && e->button() == Qt::LeftButton) resetView();
        else mousePressEvent(e);
    }

    void wheelEvent(QWheelEvent* e) override
    {
        if (image.isNull() || e->angleDelta().y() == 0) return;
        const auto pt = normalized(e->position());
        zoom = qBound(1., zoom * (e->angleDelta().y() > 0 ? 1.25 : 0.8), 16.);
        const QRectF r = imageRect();
        offset += e->position() - r.topLeft() - QPointF(pt.x() * r.width(), pt.y() * r.height());
        constrainPan();
        e->accept();
        update();
    }

private:
    QRectF imageRect() const
    {
        const QSizeF size = QSizeF(image.size()).scaled(this->size(), Qt::KeepAspectRatio) * zoom;
        return QRectF(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2) + offset, size);
    }
    QPointF normalized(QPointF p) const
    {
        auto r = imageRect();
        return {qBound(0., (p.x() - r.left()) / r.width(), 1.),
                qBound(0., (p.y() - r.top()) / r.height(), 1.)};
    }
    void constrainPan()
    {
        const auto size = imageRect().size();
        const double x = qMax(0., (size.width() - width()) / 2);
        const double y = qMax(0., (size.height() - height()) / 2);
        offset = {qBound(-x, offset.x(), x), qBound(-y, offset.y(), y)};
    }

    QRectF draft;
    QPointF anchor, head, offset, panStart;
    bool dragging = false, panning = false;
    double zoom = 1;
};

class ConveyorLiveView final : public QWidget
{
public:
    explicit ConveyorLiveView(QWidget* parent) : QWidget(parent)
    {
        setObjectName("conveyorCapturePreview");
        setAccessibleName(tr("Conveyor camera preview"));
        setMinimumSize(320, 220);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setFrame(const QImage& frame) { image = frame; update(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(28, 32, 37));
        if (image.isNull()) {
            painter.setPen(QColor(205, 211, 217));
            painter.drawText(rect(), Qt::AlignCenter, tr("Waiting for camera…"));
            return;
        }
        QRect target(QPoint(), image.size().scaled(size(), Qt::KeepAspectRatio));
        target.moveCenter(rect().center());
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(target, image);
    }

private:
    QImage image;
};

YoloDatasetDialog::YoloDatasetDialog(const QString& directory, QWidget* parent)
    : QDialog(parent), m_dir(directory), m_lock(m_dir.filePath(".deltax-labels.lock"))
{
    setWindowTitle(tr("YOLO training dataset — %1").arg(m_dir.dirName()));
    resize(1000, 660);
    auto* main = new QVBoxLayout(this);
    main->setContentsMargins(14, 12, 14, 12);
    main->setSpacing(10);
    auto* bar = new QHBoxLayout;
    main->addLayout(bar);
    auto* tabs = new QButtonGroup(this);
    m_conveyorToggle = new QPushButton(tr("Collect"), this);
    m_conveyorToggle->setObjectName("openConveyorCapture");
    m_labelTab = new QPushButton(tr("Label"), this);
    m_labelTab->setObjectName("labelDatasetImages");
    m_galleryTab = new QPushButton(tr("Gallery"), this);
    m_galleryTab->setObjectName("openDatasetGallery");
    for (auto* tab : {m_conveyorToggle, m_galleryTab, m_labelTab}) {
        tab->setCheckable(true);
        tab->setMinimumWidth(90);
        tabs->addButton(tab);
        bar->addWidget(tab);
    }
    m_labelTab->setChecked(true);
    bar->addStretch();
    m_folder = new QPushButton(tr("Change folder…"), this);
    m_folder->setToolTip(m_dir.absolutePath());
    bar->addWidget(m_folder);
    m_export = new QPushButton(tr("Export training kit…"), this);
    m_export->setObjectName("exportTrainingKit");
    bar->addWidget(m_export);

    auto* views = new QStackedWidget(this);
    main->addWidget(views, 1);
    m_gallery = new YoloImageGallery(m_dir, views);
    views->addWidget(m_gallery);
    auto* labelPage = new QWidget(views);
    views->addWidget(labelPage);
    auto* collectPage = new QWidget(views);
    views->addWidget(collectPage);
    auto* collectLayout = new QHBoxLayout(collectPage);
    collectLayout->setContentsMargins(0, 0, 0, 0);
    m_conveyorPreview = new ConveyorLiveView(collectPage);
    collectLayout->addWidget(m_conveyorPreview, 1);
    m_conveyorPanel = createConveyorPanel();
    collectLayout->addWidget(inspectorScroll(m_conveyorPanel, tr("Collection settings")));

    auto* labelLayout = new QVBoxLayout(labelPage);
    labelLayout->setContentsMargins(0, 0, 0, 0);
    auto* work = new QHBoxLayout;
    labelLayout->addLayout(work, 1);
    auto* imageColumn = new QVBoxLayout;
    work->addLayout(imageColumn, 1);
    auto* imageBar = new QHBoxLayout;
    imageColumn->addLayout(imageBar);
    m_images = new QComboBox(labelPage);
    m_images->setObjectName("datasetImages");
    m_images->setAccessibleName(tr("Dataset images"));
    m_images->setPlaceholderText(tr("No images yet"));
    m_images->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    imageBar->addWidget(m_images, 1);
    m_previous = new QPushButton(tr("Previous"), labelPage);
    m_next = new QPushButton(tr("Next"), labelPage);
    imageBar->addWidget(m_previous);
    imageBar->addWidget(m_next);
    connect(m_previous, &QPushButton::clicked, this, [this] { m_images->setCurrentIndex(m_images->currentIndex() - 1); });
    connect(m_next, &QPushButton::clicked, this, [this] { m_images->setCurrentIndex(m_images->currentIndex() + 1); });
    m_canvas = new DatasetCanvas(labelPage);
    m_canvas->setObjectName("datasetCanvas");
    imageColumn->addWidget(m_canvas, 1);
    auto* inspector = new QWidget(labelPage);
    work->addWidget(inspectorScroll(inspector, tr("Object labels")));
    auto* side = new QVBoxLayout(inspector);
    side->setContentsMargins(8, 4, 0, 0);
    m_labelStep = new QLabel(inspector);
    m_labelStep->setProperty("textRole", "section");
    side->addWidget(m_labelStep);
    side->addWidget(new QLabel(tr("Class"), this));
    auto* classRow = new QHBoxLayout;
    side->addLayout(classRow);
    m_classes = new QComboBox(this);
    m_classes->setAccessibleName(tr("Part class"));
    m_classes->setObjectName("datasetClasses");
    m_classes->setMaximumWidth(210);
    classRow->addWidget(m_classes, 1);
    auto* addClassButton = new QToolButton(this);
    addClassButton->setText("+");
    addClassButton->setAccessibleName(tr("Add class"));
    addClassButton->setToolTip(tr("Add class"));
    classRow->addWidget(addClassButton);
    m_add = new QPushButton(tr("Add object"), this);
    m_add->setObjectName("datasetAddObject");
    side->addWidget(m_add);
    m_objects = new QListWidget(this);
    m_objects->setObjectName("datasetObjects");
    m_objects->setMaximumWidth(245);
    side->addWidget(m_objects, 1);
    auto* row = new QHBoxLayout;
    side->addLayout(row);
    m_redraw = new QPushButton(tr("Redraw"), this);
    row->addWidget(m_redraw);
    m_swap = new QPushButton(tr("Swap head / tail"), this);
    m_swap->setObjectName("datasetSwapEndpoints");
    row->addWidget(m_swap);
    m_assign = new QPushButton(tr("Assign class to selection"), this);
    side->addWidget(m_assign);
    m_remove = new QPushButton(tr("Remove object"), this);
    m_remove->setObjectName("datasetRemoveObject");
    side->addWidget(m_remove);
    m_background = new QPushButton(tr("Mark as empty"), this);
    m_background->setObjectName("datasetMarkBackground");
    m_background->setToolTip(tr("Save this frame as a background example with no parts."));
    side->addWidget(m_background);
    auto* footer = new QHBoxLayout;
    labelLayout->addLayout(footer);
    m_status = new QLabel(this);
    m_status->setObjectName("datasetStatus");
    m_status->setWordWrap(true);
    footer->addWidget(m_status, 1);
    m_cancel = new QPushButton(tr("Cancel drawing"), this);
    footer->addWidget(m_cancel);
    views->setCurrentWidget(labelPage);
    connect(m_conveyorToggle, &QPushButton::toggled, this, [this, views, collectPage](bool open) {
        if (open) { views->setCurrentWidget(collectPage); scheduleAutoFilter(); }
        if (m_conveyorState == ConveyorState::Running) return;
        if (!open) m_conveyorPreview->setFrame({});
        emit conveyorViewToggled(open);
    });
    connect(m_labelTab, &QPushButton::toggled, this, [this, views, labelPage](bool open) {
        if (open) {
            views->setCurrentWidget(labelPage);
            if (m_filterBusy) resetAutoFilter();
        }
    });
    connect(m_galleryTab, &QPushButton::toggled, this, [this, views](bool open) {
        if (!open) return;
        m_gallery->setImages(m_allImages, m_excluded, m_trashed);
        views->setCurrentWidget(m_gallery);
        scheduleAutoFilter();
    });
    connect(m_gallery, &YoloImageGallery::labelRequested, this, [this](const QString& name) {
        const int index = m_images->findData(name);
        if (index < 0 || !m_labelTab->isEnabled()) return;
        m_images->setCurrentIndex(index);
        m_labelTab->setChecked(true);
    });
    connect(m_gallery, &YoloImageGallery::trashRequested, this, [this](const QStringList& names, bool bulk) {
        changeTrash(names, true, bulk);
    });
    connect(m_gallery, &YoloImageGallery::trashRestoreRequested, this, [this](const QStringList& names) {
        changeTrash(names, false);
    });
    connect(m_gallery, &YoloImageGallery::deleteRequested, this, &YoloDatasetDialog::deleteTrashedImages);
    connect(m_gallery, &YoloImageGallery::exclusionRequested, this, &YoloDatasetDialog::changeExclusions);
    connect(m_gallery, &YoloImageGallery::autoFilterToggled, this, [this](bool enabled) {
        if (!writeFilterSetting("enabled", enabled)) return;
        m_filterEnabled = enabled;
        resetAutoFilter();
    });
    connect(&m_filterWorker, &QFutureWatcherBase::finished, this, [this] {
        m_filterBusy = false;
        if (m_filterEnabled && m_runningGeneration == m_filterGeneration) {
            auto excluded = m_excluded;
            for (const auto& name : m_filterWorker.result()) {
                const auto label = m_dir.filePath("labels/" + QFileInfo(name).completeBaseName() + ".txt");
                if (!m_trashed.contains(name) && !m_kept.contains(name) && !QFileInfo::exists(label)) excluded.insert(name);
            }
            if (excluded != m_excluded) {
                const auto error = YoloTrainingKit::writeExclusions(m_dir.absolutePath(), excluded);
                if (!error.isEmpty()) {
                    m_filterEnabled = false;
                    m_gallery->setAutoFilter(false, error);
                    return;
                }
                m_autoExcluded += excluded.size() - m_excluded.size();
                m_excluded = std::move(excluded);
                refreshImageList(m_images->currentData().toString());
                if (m_galleryTab->isChecked()) m_gallery->setImages(m_allImages, m_excluded, m_trashed);
            }
        }
        scheduleAutoFilter();
    });
    connect(m_folder, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("Choose an empty folder or an existing dataset"), m_dir.absolutePath());
        if (!path.isEmpty() && QDir(path) != m_dir) {
            m_nextDirectory = path;
            accept();
        }
    });
    for (auto* button : findChildren<QPushButton*>()) button->setAutoDefault(false);
    connect(m_export, &QPushButton::clicked, this, [this] { emit exportRequested(m_dir.absolutePath()); });
    connect(m_capture, &QPushButton::clicked, this, [this] {
        m_waiting = true;
        m_conveyorStatus->setText(tr("Capturing frame…"));
        refreshControls();
        emit captureRequested();
    });
    connect(m_images, &QComboBox::currentIndexChanged, this, &YoloDatasetDialog::openImage);
    connect(addClassButton, &QToolButton::clicked, this, &YoloDatasetDialog::addClass);
    connect(m_add, &QPushButton::clicked, this, [this] { beginBox(); });
    connect(m_redraw, &QPushButton::clicked, this, [this] { beginBox(m_objects->currentRow()); });
    connect(m_cancel, &QPushButton::clicked, this, &YoloDatasetDialog::cancelDraft);
    connect(m_objects, &QListWidget::currentRowChanged, this, [this](int index) {
        m_canvas->selection = index;
        m_canvas->update();
        if (index >= 0 && index < m_labels.size()) {
            const QSignalBlocker block(m_classes);
            m_classes->setCurrentIndex(m_labels[index].classId);
        }
        refreshControls();
    });
    connect(m_classes, &QComboBox::currentIndexChanged, this, &YoloDatasetDialog::refreshControls);
    connect(m_assign, &QPushButton::clicked, this, [this] {
        const int index = m_objects->currentRow();
        auto edited = m_labels;
        edited[index].classId = m_classes->currentIndex();
        if (saveLabels(edited)) refreshLabels(index);
    });
    connect(m_swap, &QPushButton::clicked, this, [this] {
        const int index = m_objects->currentRow();
        auto edited = m_labels;
        std::swap(edited[index].head, edited[index].tail);
        if (saveLabels(edited)) refreshLabels(index);
    });
    connect(m_remove, &QPushButton::clicked, this, [this] {
        auto edited = m_labels;
        edited.removeAt(m_objects->currentRow());
        if (saveLabels(edited)) refreshLabels();
    });
    connect(m_background, &QPushButton::clicked, this, [this] {
        if (saveLabels({}, true)) refreshLabels();
    });
    m_canvas->hint = [this](const QString& text) { m_status->setText(text); refreshControls(); };
    m_canvas->complete = [this](QRectF box, QPointF head, QPointF tail) { finishBox(box, head, tail); };
    initializeDirectory();
    refreshControls();
}

QWidget* YoloDatasetDialog::createConveyorPanel()
{
    auto* panel = new QWidget(this);
    panel->setMinimumWidth(220);
    auto* row = new QVBoxLayout(panel);
    row->setContentsMargins(8, 4, 0, 0);
    const auto heading = [&](const QString& text) {
        auto* label = new QLabel(text, panel);
        label->setProperty("textRole", "section");
        row->addWidget(label);
    };
    heading(tr("Conveyor collection"));
    m_conveyorStatus = new QLabel(tr("Clear the belt in the camera view, then learn its background."), panel);
    m_conveyorStatus->setObjectName("conveyorCaptureStatus");
    m_conveyorStatus->setWordWrap(true);
    row->addWidget(m_conveyorStatus);
    m_conveyorLearn = new QPushButton(tr("Learn empty belt"), panel);
    m_conveyorLearn->setObjectName("learnConveyorReference");
    m_conveyorLearn->setToolTip(tr("Run the belt with the camera crop clear of parts while it learns the background."));
    row->addWidget(m_conveyorLearn);
    m_conveyorRun = new QPushButton(tr("Start"), panel);
    m_conveyorRun->setObjectName("runConveyorCapture");
    row->addWidget(m_conveyorRun);
    m_conveyorCount = new QLabel(tr("%1 saved").arg(0), panel);
    m_conveyorCount->setObjectName("conveyorSavedCount");
    row->addWidget(m_conveyorCount);
    auto* settingsToggle = new QToolButton(panel);
    settingsToggle->setText(tr("Capture settings"));
    settingsToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    settingsToggle->setArrowType(Qt::RightArrow);
    settingsToggle->setCheckable(true);
    row->addWidget(settingsToggle);
    auto* settings = new QWidget(panel);
    auto* settingsLayout = new QVBoxLayout(settings);
    settingsLayout->setContentsMargins(0, 0, 0, 0);
    m_conveyorFps = new QSpinBox(panel);
    m_conveyorFps->setObjectName("conveyorCaptureFps");
    m_conveyorFps->setAccessibleName(tr("Sampling rate"));
    m_conveyorFps->setToolTip(tr("Camera samples per second. Use a higher rate for faster parts."));
    m_conveyorFps->setSuffix(tr(" fps"));
    m_conveyorFps->setRange(1, 30);
    m_conveyorFps->setValue(12);
    settingsLayout->addWidget(m_conveyorFps);
    m_conveyorSimilar = new QCheckBox(tr("Skip similar views"), panel);
    m_conveyorSimilar->setObjectName("skipSimilarConveyorViews");
    m_conveyorSimilar->setToolTip(tr("Skip near-identical views from recent passes. Turn off to collect each passage."));
    m_conveyorSimilar->setChecked(true);
    settingsLayout->addWidget(m_conveyorSimilar);
    row->addWidget(settings);
    settings->hide();
    connect(settingsToggle, &QToolButton::toggled, settings, [settings, settingsToggle](bool open) {
        settings->setVisible(open);
        settingsToggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    });
    row->addStretch();
    heading(tr("Single image"));
    m_capture = new QPushButton(tr("Capture frame"), panel);
    m_capture->setObjectName("captureDatasetFrame");
    m_capture->setToolTip(tr("Save one camera frame and open it for labeling."));
    row->addWidget(m_capture);

    connect(m_conveyorLearn, &QPushButton::clicked, this, [this] {
        m_conveyorState = ConveyorState::Learning;
        m_conveyorStatus->setText(tr("Learning empty belt…"));
        refreshControls();
        emit conveyorReferenceRequested();
    });
    connect(m_conveyorRun, &QPushButton::clicked, this, [this] {
        if (m_conveyorState != ConveyorState::Ready) {
            stopConveyor();
            return;
        }
        m_conveyorState = ConveyorState::Running;
        m_conveyorSaved = 0;
        m_similarSkipped = 0;
        updateConveyorCount();
        m_conveyorStatus->setText(tr("Watching"));
        refreshControls();
        emit conveyorStarted(m_conveyorFps->value());
    });
    connect(&m_conveyorWriter, &QFutureWatcherBase::finished, this, [this] {
        m_conveyorSaving = false;
        const auto error = m_conveyorWriter.result();
        if (error.isEmpty()) {
            appendFrame(m_conveyorFile, false);
            ++m_conveyorSaved;
            updateConveyorCount();
            if (m_conveyorState != ConveyorState::Running)
                selectFirstConveyorFrame();
            refreshControls();
            emit conveyorFrameStored();
        } else {
            conveyorCaptureFailed(tr("Could not save the frame. %1").arg(error));
        }
        if (m_pendingClose)
            QDialog::done(*m_pendingClose);
    });
    return panel;
}

bool YoloDatasetDialog::skipSimilarConveyorViews() const
{
    return m_conveyorSimilar->isChecked();
}

void YoloDatasetDialog::conveyorSimilarViewSkipped()
{
    if (m_conveyorState != ConveyorState::Running || !skipSimilarConveyorViews())
        return;
    ++m_similarSkipped;
    updateConveyorCount();
}

void YoloDatasetDialog::updateConveyorCount()
{
    m_conveyorCount->setText(m_similarSkipped ? tr("%1 saved · %2 similar").arg(m_conveyorSaved).arg(m_similarSkipped)
                                             : tr("%1 saved").arg(m_conveyorSaved));
}

void YoloDatasetDialog::conveyorReferenceReady(const QImage& reference)
{
    if (m_conveyorState != ConveyorState::Learning) return;
    m_conveyorState = ConveyorState::Ready;
    QString error;
    if (!reference.isNull()) {
        error = writeFrame(m_dir.filePath(".empty-belt.png"), reference);
        if (error.isEmpty()) resetAutoFilter();
    }
    m_conveyorStatus->setText(error.isEmpty() ? tr("Ready") : tr("Ready. Could not save the gallery reference: %1").arg(error));
    refreshControls();
}

void YoloDatasetDialog::stopConveyor()
{
    if (m_conveyorState != ConveyorState::Learning && m_conveyorState != ConveyorState::Running)
        return;
    m_conveyorState = m_conveyorState == ConveyorState::Running ? ConveyorState::Ready : ConveyorState::Idle;
    m_conveyorStatus->setText(m_conveyorState == ConveyorState::Ready ? tr("Stopped") : tr("Reference canceled"));
    emit conveyorStopped();
    selectFirstConveyorFrame();
    refreshControls();
}

void YoloDatasetDialog::conveyorCaptureFailed(const QString& reason)
{
    stopConveyor();
    m_conveyorState = ConveyorState::Idle;
    m_conveyorStatus->setText(reason);
    m_conveyorPreview->setFrame({});
    refreshControls();
}

void YoloDatasetDialog::done(int result)
{
    stopConveyor();
    if (m_conveyorSaving) {
        m_pendingClose = result;
        setEnabled(false);
        return;
    }
    QDialog::done(result);
}

void YoloDatasetDialog::updateConveyorPreview(const QImage& image, int visibleObjects)
{
    if (!m_conveyorToggle->isChecked())
        return;
    if (!image.isNull())
        m_conveyorPreview->setFrame(image);
    if (m_conveyorState == ConveyorState::Running) {
        m_conveyorStatus->setText(visibleObjects < 0 ? tr("Watching") :
                                  visibleObjects == 0 ? tr("Waiting for parts") :
                                  tr("%1 in view").arg(visibleObjects));
    }
}

bool YoloDatasetDialog::acceptConveyorFrame(const QImage& image)
{
    if (m_conveyorState != ConveyorState::Running || m_conveyorSaving || image.isNull())
        return false;
    m_conveyorFile = frameName();
    const QString path = m_dir.filePath("images/" + m_conveyorFile);
    m_conveyorSaving = true;
    m_conveyorWriter.setFuture(QtConcurrent::run([path, image] { return writeFrame(path, image); }));
    return true;
}

void YoloDatasetDialog::selectFirstConveyorFrame()
{
    if (m_images->currentIndex() < 0 && m_images->count() > 0)
        m_images->setCurrentIndex(0);
}

void YoloDatasetDialog::showGallery()
{
    m_galleryTab->setChecked(true);
}

void YoloDatasetDialog::showCollection()
{
    m_conveyorToggle->setChecked(true);
}

void YoloDatasetDialog::initializeDirectory()
{
    auto entries = m_dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    entries.removeAll(".DS_Store");
    entries.removeAll(".deltax-labels.lock");
    const bool existing = QFileInfo(m_dir.filePath("classes.txt")).isFile()
        && QDir(m_dir.filePath("images")).exists() && QDir(m_dir.filePath("labels")).exists();
    if (!m_dir.exists() || (!entries.isEmpty() && !existing)) {
        m_startupError = tr("Choose an empty folder or a dataset containing classes.txt, images and labels.");
        return;
    }
    m_lock.setStaleLockTime(0);
    if (!m_lock.tryLock()) {
        m_startupError = tr("This dataset is open in another window or its folder is read-only.");
        return;
    }
    QFile classes(m_dir.filePath("classes.txt"));
    if (existing) {
        if (!classes.open(QIODevice::ReadOnly)) { m_startupError = classes.errorString(); return; }
        QStringList names;
        while (!classes.atEnd()) {
            const QString name = QString::fromUtf8(classes.readLine()).trimmed();
            if (name.isEmpty() || names.contains(name)) {
                m_startupError = tr("classes.txt contains a blank or duplicate class.");
                return;
            }
            names << name;
        }
        if (names.isEmpty()) { m_startupError = tr("classes.txt contains no classes."); return; }
        m_classes->addItems(names);
    } else {
        if (!m_dir.mkpath("images") || !m_dir.mkpath("labels")) {
            m_startupError = tr("Could not create images and labels in this folder.");
            return;
        }
        if (!writeAtomic(classes.fileName(), "part\n", m_startupError)) return;
        m_classes->addItem("part");
    }
    QDir images(m_dir.filePath("images"));
    m_allImages = images.entryList({"*.png", "*.jpg", "*.jpeg"}, QDir::Files, QDir::Name);
    QSet<QString> stems;
    for (const auto& file : m_allImages) {
        const auto stem = QFileInfo(file).completeBaseName().toCaseFolded();
        if (stems.contains(stem)) {
            m_startupError = tr("Each dataset image needs a unique filename stem.");
            return;
        }
        stems.insert(stem);
    }
    m_startupError = YoloTrainingKit::readExclusions(m_dir.absolutePath(), m_excluded);
    if (!isReady()) return;
    m_startupError = YoloTrainingKit::readTrash(m_dir.absolutePath(), m_trashed);
    if (!isReady()) return;
    QSettings options(m_dir.filePath(".dataset-filter.ini"), QSettings::IniFormat);
    m_filterEnabled = options.value("enabled", true).toBool();
    const auto names = options.value("kept").toStringList();
    m_kept = QSet<QString>(names.begin(), names.end());
    refreshImageList();
    resetAutoFilter();
}

void YoloDatasetDialog::refreshImageList(const QString& preferred)
{
    {
        const QSignalBlocker block(m_images);
        m_images->clear();
        m_reviewed = 0;
        for (const auto& file : m_allImages) {
            if (m_excluded.contains(file) || m_trashed.contains(file)) continue;
            const bool reviewed = QFileInfo::exists(m_dir.filePath("labels/" + QFileInfo(file).completeBaseName() + ".txt"));
            m_reviewed += reviewed;
            m_images->addItem(tr("Image %1 · %2").arg(m_images->count() + 1).arg(reviewed ? tr("Reviewed") : tr("Unlabeled")), file);
            m_images->setItemData(m_images->count() - 1, file, Qt::ToolTipRole);
        }
        const int index = m_images->findData(preferred);
        m_images->setCurrentIndex(index >= 0 ? index : m_images->count() - 1);
    }
    openImage();
}

bool YoloDatasetDialog::writeFilterSetting(const QString& key, const QVariant& value)
{
    QSettings options(m_dir.filePath(".dataset-filter.ini"), QSettings::IniFormat);
    options.setValue(key, value);
    options.sync();
    if (options.status() == QSettings::NoError) return true;
    m_gallery->setAutoFilter(m_filterEnabled, tr("Cannot save filter settings."));
    return false;
}

void YoloDatasetDialog::resetAutoFilter()
{
    ++m_filterGeneration;
    m_autoFilter.reset();
    m_filterQueue.clear();
    if (m_filterEnabled) {
        QStringList others;
        for (const auto& name : m_allImages) {
            if (m_excluded.contains(name) || m_trashed.contains(name)) continue;
            const auto label = m_dir.filePath("labels/" + QFileInfo(name).completeBaseName() + ".txt");
            if (m_kept.contains(name) || QFileInfo::exists(label)) m_filterQueue.append(name);
            else others.append(name);
        }
        m_filterQueue.append(others);
        m_autoFilter = std::make_shared<DatasetImageFilter>(m_dir);
    }
    scheduleAutoFilter();
}

void YoloDatasetDialog::scheduleAutoFilter()
{
    if (!m_filterEnabled || !m_autoFilter || m_labelTab->isChecked() || m_filterQueue.isEmpty()) {
        m_gallery->setAutoFilter(m_filterEnabled, m_filterEnabled && m_autoExcluded ?
            tr("%1 auto-excluded this session").arg(m_autoExcluded) :
            m_filterEnabled && !m_allImages.isEmpty() && m_filterQueue.isEmpty() ? tr("Up to date") : QString());
        return;
    }
    if (m_filterBusy) return;
    m_gallery->setAutoFilter(true, tr("Checking images…"));
    QStringList batch;
    while (batch.size() < 12 && !m_filterQueue.isEmpty()) batch.append(m_filterQueue.takeFirst());
    m_filterBusy = true;
    m_runningGeneration = m_filterGeneration;
    m_filterWorker.setFuture(QtConcurrent::run([engine = m_autoFilter, batch, kept = m_kept] {
        return engine->analyze(batch, kept);
    }));
}

void YoloDatasetDialog::refreshAfterCleanup()
{
    refreshImageList(m_images->currentData().toString());
    m_gallery->setImages(m_allImages, m_excluded, m_trashed);
    resetAutoFilter();
}

void YoloDatasetDialog::changeTrash(const QStringList& names, bool moveToTrash, bool openTrash)
{
    auto updated = m_trashed;
    auto kept = m_kept;
    int changed = 0;
    for (const auto& name : names) {
        if (!m_allImages.contains(name) || m_trashed.contains(name) == moveToTrash) continue;
        if (moveToTrash) {
            updated.insert(name);
        } else {
            updated.remove(name);
            if (!m_excluded.contains(name)) kept.insert(name);
        }
        ++changed;
    }
    if (!changed) {
        if (!moveToTrash) m_gallery->showCleanupResult(tr("The image file is missing."));
        return;
    }
    if (kept != m_kept) {
        if (!writeFilterSetting("kept", kept.values())) return;
        m_kept = std::move(kept);
    }
    const auto error = YoloTrainingKit::writeTrash(m_dir.absolutePath(), updated);
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("Update Trash"), error);
        return;
    }
    m_trashed = std::move(updated);
    refreshAfterCleanup();
    m_gallery->showCleanupResult(moveToTrash ? tr("%1 moved to Trash").arg(changed) :
                                               tr("%1 restored").arg(changed));
    if (openTrash) m_gallery->showTrash();
}

void YoloDatasetDialog::deleteTrashedImages(const QStringList& names)
{
    QMessageBox confirm(QMessageBox::Warning, tr("Permanently delete images"),
        names.size() == 1 ? tr("Permanently delete this image and its label from disk?") :
                            tr("Permanently delete %1 images and their labels from disk?").arg(names.size()),
        QMessageBox::Cancel, this);
    confirm.setObjectName("confirmGalleryDelete");
    auto* deleteButton = confirm.addButton(tr("Delete permanently"), QMessageBox::DestructiveRole);
    confirm.setDefaultButton(QMessageBox::Cancel);
    confirm.exec();
    if (confirm.clickedButton() != deleteButton) return;

    const auto removeFile = [](const QString& path) {
        const QFileInfo info(path);
        return (!info.exists() && !info.isSymLink()) || QFile::remove(path);
    };
    QSet<QString> deleted;
    QStringList failures;
    for (const auto& name : names) {
        const QFileInfo info(name);
        const auto suffix = info.suffix().toLower();
        if (!m_trashed.contains(name) || name.contains('/') || name.contains('\\') ||
            (suffix != "png" && suffix != "jpg" && suffix != "jpeg")) {
            failures.append(name);
            continue;
        }
        const auto image = m_dir.filePath("images/" + name);
        const auto stem = info.completeBaseName();
        const auto label = m_dir.filePath("labels/" + stem + ".txt");
        if (!removeFile(image)) {
            failures.append(name);
            continue;
        }
        m_allImages.removeAll(name);
        // A failed label removal remains in Trash for a retry. Protect any
        // replacement image with the same stem from a stale Trash entry.
        const auto conflicts = [&](const QString& other) {
            return QFileInfo(other).completeBaseName().compare(stem, Qt::CaseInsensitive) == 0;
        };
        if (std::any_of(m_allImages.cbegin(), m_allImages.cend(), conflicts) || removeFile(label))
            deleted.insert(name);
        else
            failures.append(name);
    }

    // Clear exclusions first. The Trash manifest continues to suppress any
    // entry while its files are being removed or metadata is being updated.
    const auto updatedExclusions = m_excluded - deleted;
    const auto updatedTrash = m_trashed - deleted;
    QString error;
    if (updatedExclusions != m_excluded) {
        error = YoloTrainingKit::writeExclusions(m_dir.absolutePath(), updatedExclusions);
        if (error.isEmpty()) m_excluded = updatedExclusions;
    }
    if (error.isEmpty() && updatedTrash != m_trashed) {
        error = YoloTrainingKit::writeTrash(m_dir.absolutePath(), updatedTrash);
        if (error.isEmpty()) m_trashed = updatedTrash;
    }
    refreshAfterCleanup();
    m_gallery->showCleanupResult(tr("%1 permanently deleted").arg(deleted.size()));
    if (!failures.isEmpty() || !error.isEmpty()) {
        QString message = error;
        if (!failures.isEmpty()) {
            const auto files = failures.mid(0, 5).join('\n');
            message += tr("\nCould not fully remove %1. These items are still in Trash.\n%2")
                           .arg(failures.size()).arg(files);
        }
        QMessageBox::warning(this, tr("Could not empty Trash"), message.trimmed());
    }
}

void YoloDatasetDialog::changeExclusions(const QStringList& names, bool exclude)
{
    auto updated = m_excluded;
    for (const QString& name : names) {
        if (exclude) updated.insert(name);
        else updated.remove(name);
    }
    if (!exclude) {
        auto kept = m_kept;
        for (const auto& name : names) kept.insert(name);
        if (!writeFilterSetting("kept", kept.values())) return;
        m_kept = std::move(kept);
    }
    const auto error = YoloTrainingKit::writeExclusions(m_dir.absolutePath(), updated);
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("Update gallery"), error);
        return;
    }
    m_excluded = std::move(updated);
    refreshAfterCleanup();
}

void YoloDatasetDialog::addClass()
{
    bool ok;
    const QString name = QInputDialog::getText(this, tr("Add class"), tr("Class name"),
                                               QLineEdit::Normal, {}, &ok).trimmed();
    if (!ok || name.isEmpty()) return;
    if (m_classes->findText(name, Qt::MatchFixedString) >= 0 || name.contains('\n') || name.contains('\r')) {
        m_status->setText(tr("Use a unique, single-line class name."));
        return;
    }
    QByteArray content;
    for (int i = 0; i < m_classes->count(); ++i) content += m_classes->itemText(i).toUtf8() + '\n';
    content += name.toUtf8() + '\n';
    QString error;
    if (!writeAtomic(m_dir.filePath("classes.txt"), content, error)) {
        m_status->setText(error);
        return;
    }
    m_classes->addItem(name);
    m_classes->setCurrentText(name);

}

QString YoloDatasetDialog::labelsPath() const
{
    return m_dir.filePath("labels/" + QFileInfo(m_images->currentData().toString()).completeBaseName() + ".txt");
}

void YoloDatasetDialog::openImage()
{
    m_canvas->start(DatasetCanvas::Idle);
    m_replace = -1;
    m_labels.clear();
    m_editable = false;
    m_canvas->image = {};
    m_canvas->resetView();
    refreshLabels();
    if (m_images->currentIndex() < 0) { m_status->clear(); return; }
    const auto file = m_images->currentData().toString();
    QImageReader reader(m_dir.filePath("images/" + file));
    m_canvas->image = reader.read();
    if (m_canvas->image.isNull()) { m_status->setText(reader.errorString()); return; }
    QFile labels(labelsPath());
    if (labels.exists()) {
        if (!labels.open(QIODevice::ReadOnly)) { m_status->setText(labels.errorString()); return; }
        QList<YoloPoseLabel> loaded;
        while (!labels.atEnd()) {
            const auto line = labels.readLine().trimmed();
            if (line.isEmpty()) continue;
            YoloPoseLabel label;
            if (!readLabel(line, m_classes->count(), label)) {
                m_status->setText(tr("Invalid head/tail label in %1. Fix the file to resume editing.").arg(labels.fileName()));
                return;
            }
            loaded.append(label);
        }
        m_labels = loaded;
    }
    m_editable = true;
    refreshLabels();
    updateImageTitle();
    if (!labels.exists()) beginBox();
    else m_status->setText(m_labels.isEmpty() ? tr("Saved as background.") : tr("Labels saved."));
}

void YoloDatasetDialog::refreshLabels(int select)
{
    const QSignalBlocker block(m_objects);
    m_objects->clear();
    for (int i = 0; i < m_labels.size(); ++i)
        m_objects->addItem(QStringLiteral("%1   %2").arg(i + 1).arg(m_classes->itemText(m_labels[i].classId)));
    m_objects->setCurrentRow(select);
    m_canvas->labels = m_labels;
    m_canvas->selection = select;
    m_canvas->update();
    refreshControls();
}

void YoloDatasetDialog::refreshControls()
{
    const bool partial = m_canvas->stage == DatasetCanvas::Head || m_canvas->stage == DatasetCanvas::Tail;
    const bool selected = m_objects->currentRow() >= 0 && m_canvas->stage == DatasetCanvas::Idle;
    const bool collecting = m_conveyorState == ConveyorState::Learning || m_conveyorState == ConveyorState::Running;
    const bool cameraFree = !m_waiting && !collecting && !m_conveyorSaving;
    const bool canBrowse = !partial && !m_waiting;
    m_labelStep->setText(m_canvas->stage == DatasetCanvas::Box ? tr("1 / 3   Draw box") :
                         m_canvas->stage == DatasetCanvas::Head ? tr("2 / 3   Click head") :
                         m_canvas->stage == DatasetCanvas::Tail ? tr("3 / 3   Click tail") : tr("Objects"));
    m_images->setEnabled(canBrowse);
    m_previous->setEnabled(canBrowse && m_images->currentIndex() > 0);
    m_next->setEnabled(canBrowse && m_images->currentIndex() + 1 < m_images->count());
    m_galleryTab->setText(tr("Gallery (%1)").arg(m_images->count()));
    m_galleryTab->setEnabled(isReady() && canBrowse && m_conveyorState != ConveyorState::Learning);
    m_gallery->setLabelingAvailable(cameraFree);
    m_labelTab->setEnabled(cameraFree);
    m_folder->setEnabled(!partial && cameraFree);
    m_export->setToolTip(m_reviewed ? tr("Export %1 reviewed images for training.").arg(m_reviewed)
                                    : tr("Label a part or mark an image as empty to enable export."));
    m_export->setEnabled(!partial && cameraFree && isReady() && m_reviewed > 0);
    m_capture->setEnabled(!partial && cameraFree && isReady());
    m_conveyorToggle->setEnabled(isReady() && canBrowse);
    m_conveyorLearn->setVisible(!collecting);
    m_conveyorRun->setVisible(m_conveyorState != ConveyorState::Idle);
    m_conveyorLearn->setEnabled(cameraFree && isReady());
    m_conveyorFps->setEnabled(!collecting);
    m_conveyorSimilar->setEnabled(!collecting);
    UiTheme::setControlRole(m_conveyorRun, collecting ? QStringLiteral("danger") : QStringLiteral("success"));
    m_conveyorRun->setText(collecting ? tr("Stop") : tr("Start"));
    m_conveyorRun->setEnabled(collecting || (cameraFree && m_conveyorState == ConveyorState::Ready));
    m_add->setEnabled(m_editable && !m_waiting && m_canvas->stage == DatasetCanvas::Idle);
    m_redraw->setVisible(m_editable && selected);
    m_swap->setVisible(m_editable && selected);
    m_assign->setVisible(m_editable && selected && m_labels[m_objects->currentRow()].classId != m_classes->currentIndex());
    m_remove->setVisible(m_editable && selected);
    m_background->setEnabled(m_editable && !partial && m_labels.isEmpty() && !QFileInfo::exists(labelsPath()));
    m_objects->setEnabled(m_canvas->stage == DatasetCanvas::Idle);
    m_cancel->setVisible(m_canvas->stage != DatasetCanvas::Idle);
}

void YoloDatasetDialog::beginBox(int replace)
{
    m_replace = replace;
    if (replace < 0) {
        m_objects->setCurrentRow(-1);
        m_objects->clearSelection();
    }
    m_canvas->start(DatasetCanvas::Box);
    m_status->setText(tr("Drag a box around the whole part."));
    refreshControls();
}

void YoloDatasetDialog::cancelDraft()
{
    m_replace = -1;
    m_canvas->start(DatasetCanvas::Idle);
    m_status->setText(tr("Select an object to edit, or add another."));
    refreshControls();
}

void YoloDatasetDialog::finishBox(const QRectF& box, const QPointF& head, const QPointF& tail)
{
    auto edited = m_labels;
    const YoloPoseLabel label{m_classes->currentIndex(), box, head, tail};
    const int row = m_replace >= 0 ? m_replace : edited.size();
    if (m_replace >= 0) edited[m_replace] = label;
    else edited.append(label);
    if (!saveLabels(edited)) return;
    m_replace = -1;
    m_canvas->start(DatasetCanvas::Idle);
    refreshLabels(row);
}

bool YoloDatasetDialog::saveLabels(const QList<YoloPoseLabel>& labels, bool background)
{
    const auto path = labelsPath();
    const bool previouslyReviewed = QFileInfo::exists(path);
    if (labels.isEmpty() && !background) {
        if (QFileInfo::exists(path) && !QFile::remove(path)) {
            m_status->setText(tr("Could not remove the label file."));
            return false;
        }
    } else {
        QByteArray content;
        for (const auto& part : labels) {
            content += QByteArray::number(part.classId);
            const auto append = [&](double value) { content += ' ' + QByteArray::number(value, 'f', 8); };
            append(part.box.center().x()); append(part.box.center().y());
            append(part.box.width()); append(part.box.height());
            append(part.head.x()); append(part.head.y()); content += " 2";
            append(part.tail.x()); append(part.tail.y()); content += " 2\n";
        }
        QString error;
        if (!writeAtomic(path, content, error)) { m_status->setText(error); return false; }
    }
    m_reviewed += int(QFileInfo::exists(path)) - int(previouslyReviewed);
    m_labels = labels;
    m_canvas->start(DatasetCanvas::Idle);
    m_status->setText(background ? tr("Saved as background.") :
                      labels.isEmpty() ? tr("Unlabeled frame.") : tr("Labels saved."));
    updateImageTitle();
    resetAutoFilter();
    return true;
}

void YoloDatasetDialog::updateImageTitle()
{
    const auto status = !QFileInfo::exists(labelsPath()) ? tr("Unlabeled") :
                        m_labels.isEmpty() ? tr("Background") : m_labels.size() == 1 ? tr("1 object") : tr("%1 objects").arg(m_labels.size());
    m_images->setItemText(m_images->currentIndex(), tr("Image %1 · %2").arg(m_images->currentIndex() + 1).arg(status));
}

void YoloDatasetDialog::acceptCapture(const QImage& image)
{
    if (!m_waiting) return;
    if (image.isNull()) { captureFailed(tr("No image received. Check the camera source and try again.")); return; }
    const auto name = frameName();
    const QString error = writeFrame(m_dir.filePath("images/" + name), image);
    if (!error.isEmpty()) {
        captureFailed(tr("Could not save the frame. %1").arg(error));
        return;
    }
    m_waiting = false;
    appendFrame(name, true);
    m_labelTab->setChecked(true);
}

void YoloDatasetDialog::appendFrame(const QString& name, bool select)
{
    m_allImages.append(name);
    if (m_galleryTab->isChecked()) m_gallery->appendImage(name);
    {
        const QSignalBlocker block(m_images);
        const int current = m_images->currentIndex();
        m_images->addItem(tr("Image %1 · Unlabeled").arg(m_images->count() + 1), name);
        m_images->setItemData(m_images->count() - 1, name, Qt::ToolTipRole);
        m_images->setCurrentIndex(select ? m_images->count() - 1 : current);
    }
    if (select) openImage();
    if (m_filterEnabled) {
        m_filterQueue.append(name);
        if (!select) scheduleAutoFilter();
    }
}

void YoloDatasetDialog::captureFailed(const QString& message)
{
    m_waiting = false;
    m_status->setText(message);
    m_conveyorStatus->setText(message);
    refreshControls();
}
