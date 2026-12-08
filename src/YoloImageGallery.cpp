#include "UiTheme.h"
#include "YoloImageGallery.h"

#include <QCache>
#include <QCheckBox>
#include <QSignalBlocker>
#include <QShortcut>
#include <QScrollBar>
#include <QComboBox>
#include <QFutureWatcher>
#include <QImageReader>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace {
// Decode only visible tiles, one at a time. Full-size camera frames never enter the cache.
class ThumbnailDelegate final : public QStyledItemDelegate
{
public:
    ThumbnailDelegate(const QDir& dataset, QListWidget* grid)
        : QStyledItemDelegate(grid), images(dataset.filePath("images")), grid(grid)
    {
        connect(&worker, &QFutureWatcherBase::finished, this, [this] {
            cache.insert(loading, new QPixmap(QPixmap::fromImage(worker.result())));
            loading.clear();
            this->grid->viewport()->update();
        });
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto name = index.data(Qt::UserRole).toString();
        const auto* thumb = cache.object(name);
        if (!thumb && loading.isEmpty()) {
            loading = name;
            worker.setFuture(QtConcurrent::run([path = images.filePath(name)] {
                QImageReader reader(path);
                const QSize size = reader.size();
                if (size.isValid()) reader.setScaledSize(size.scaled(300, 200, Qt::KeepAspectRatio));
                return reader.read();
            }));
        }
        painter->save();
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const QRect card = option.rect.adjusted(3, 3, -3, -3);
        painter->fillRect(card, selected ? option.palette.highlight() : option.palette.alternateBase());
        const QRect picture = card.adjusted(3, 3, -3, -25);
        if (thumb && !thumb->isNull()) {
            QRect target(QPoint(), thumb->size().scaled(picture.size(), Qt::KeepAspectRatio));
            target.moveCenter(picture.center());
            painter->setRenderHint(QPainter::SmoothPixmapTransform);
            painter->drawPixmap(target, *thumb);
        } else if (thumb) {
            painter->setPen(option.palette.text().color());
            painter->drawText(picture, Qt::AlignCenter, tr("Unreadable image"));
        }
        painter->setPen(selected ? option.palette.highlightedText().color() : option.palette.text().color());
        painter->drawText(QRect(card.left()+5, picture.bottom()+1, card.width()-10, 24),
                          Qt::AlignCenter, index.data().toString());
        painter->restore();
    }

private:
    QDir images;
    QListWidget* grid;
    mutable QCache<QString, QPixmap> cache{256};
    mutable QFutureWatcher<QImage> worker;
    mutable QString loading;
};
}

YoloImageGallery::YoloImageGallery(const QDir& dataset, QWidget* parent) : QWidget(parent), m_dataset(dataset)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QHBoxLayout;
    layout->addLayout(bar);
    m_filter = new QComboBox(this);
    m_filter->setObjectName("galleryFilter");
    m_filter->setAccessibleName(tr("Show images"));
    m_filter->addItems({tr("In dataset"), tr("Excluded"), tr("Trash")});
    bar->addWidget(m_filter);
    m_count = new QLabel(this);
    bar->addWidget(m_count);
    bar->addStretch();
    auto* actions = new QHBoxLayout;
    layout->addLayout(actions);
    m_label = new QPushButton(tr("Label image"), this);
    actions->addWidget(m_label);
    m_action = new QPushButton(this);
    m_action->setObjectName("galleryExcludeRestore");
    actions->addWidget(m_action);
    m_delete = new QPushButton(this);
    m_delete->setObjectName("galleryDeleteSelected");
    actions->addWidget(m_delete);
    m_bulk = new QPushButton(this);
    m_bulk->setObjectName("galleryBulkCleanup");
    actions->addWidget(m_bulk);
    actions->addStretch();
    m_grid = new QListWidget(this);
    m_grid->setObjectName("datasetGalleryGrid");
    m_grid->setAccessibleName(tr("Dataset thumbnails"));
    m_grid->setViewMode(QListView::IconMode);
    m_grid->setResizeMode(QListView::Adjust);
    m_grid->setMovement(QListView::Static);
    m_grid->setGridSize({160, 128});
    m_grid->setUniformItemSizes(true);
    m_grid->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_grid->setItemDelegate(new ThumbnailDelegate(dataset, m_grid));
    layout->addWidget(m_grid, 1);
    auto* footer = new QHBoxLayout;
    layout->addLayout(footer);
    m_autoFilter = new QCheckBox(tr("Auto-filter"), this);
    m_autoFilter->setObjectName("datasetAutoFilter");
    m_autoFilter->setToolTip(tr("Exclude near-duplicate views and frames matching an empty-belt reference. Labeled and restored images are kept."));
    footer->addWidget(m_autoFilter);
    m_filterStatus = new QLabel(this);
    m_filterStatus->setObjectName("datasetFilterStatus");
    m_filterStatus->setWordWrap(true);
    footer->addWidget(m_filterStatus);
    footer->addStretch();
    m_cleanupStatus = new QLabel(this);
    m_cleanupStatus->setObjectName("galleryCleanupStatus");
    m_cleanupStatus->setWordWrap(true);
    footer->addWidget(m_cleanupStatus);
    connect(m_autoFilter, &QCheckBox::toggled, this, &YoloImageGallery::autoFilterToggled);
    connect(m_filter, &QComboBox::currentIndexChanged, this, &YoloImageGallery::populate);
    connect(m_grid, &QListWidget::itemSelectionChanged, this, &YoloImageGallery::updateActions);
    connect(m_grid, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        if (m_labelingAvailable && m_filter->currentIndex() == Included) emit labelRequested(item->data(Qt::UserRole).toString());
    });
    connect(m_label, &QPushButton::clicked, this, [this] {
        const auto selected = m_grid->selectedItems();
        if (selected.size() == 1) emit labelRequested(selected.first()->data(Qt::UserRole).toString());
    });
    connect(m_action, &QPushButton::clicked, this, [this] {
        const auto names = visibleNames(true);
        if (names.isEmpty()) return;
        if (m_filter->currentIndex() == Trash) emit trashRestoreRequested(names);
        else emit exclusionRequested(names, m_filter->currentIndex() == Included);
    });
    connect(m_delete, &QPushButton::clicked, this, [this] {
        const auto names = visibleNames(true);
        if (names.isEmpty()) return;
        if (m_filter->currentIndex() == Trash) emit deleteRequested(names);
        else emit trashRequested(names, false);
    });
    connect(m_bulk, &QPushButton::clicked, this, [this] {
        const auto names = visibleNames(false);
        if (names.isEmpty()) return;
        if (m_filter->currentIndex() == Trash) emit deleteRequested(names);
        else emit trashRequested(names, true);
    });
    QList<QKeySequence> deleteKeys{QKeySequence(Qt::Key_Delete)};
#ifdef Q_OS_MACOS
    // The key labeled Delete on most Mac keyboards sends Backspace.
    deleteKeys.append(QKeySequence(Qt::Key_Backspace));
    deleteKeys.append(QKeySequence(Qt::CTRL | Qt::Key_Backspace));
#endif
    auto* shortcut = new QShortcut(this);
    shortcut->setKeys(deleteKeys);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, m_delete, &QPushButton::click);
    updateActions();
}

void YoloImageGallery::setAutoFilter(bool enabled, const QString& status)
{
    const QSignalBlocker block(m_autoFilter);
    m_autoFilter->setChecked(enabled);
    m_filterStatus->setText(status);
}

void YoloImageGallery::showTrash()
{
    m_filter->setCurrentIndex(Trash);
}

void YoloImageGallery::showCleanupResult(const QString& message)
{
    m_cleanupStatus->setText(message);
}

QStringList YoloImageGallery::visibleNames(bool selectedOnly) const
{
    QStringList names;
    for (int i = 0; i < m_grid->count(); ++i) {
        const auto* item = m_grid->item(i);
        if (!selectedOnly || item->isSelected()) names.append(item->data(Qt::UserRole).toString());
    }
    return names;
}

void YoloImageGallery::setImages(const QStringList& names, const QSet<QString>& excluded,
                                 const QSet<QString>& trashed)
{
    QSet<QString> selection;
    for (const auto* item : m_grid->selectedItems()) selection.insert(item->data(Qt::UserRole).toString());
    const int scroll = m_grid->verticalScrollBar()->value();
    m_names = names;
    m_excluded = excluded;
    m_trashed = trashed;
    populate();
    if (!selection.isEmpty()) {
        const QSignalBlocker block(m_grid);
        for (int i = 0; i < m_grid->count(); ++i) {
            auto* item = m_grid->item(i);
            if (selection.contains(item->data(Qt::UserRole).toString())) item->setSelected(true);
        }
    }
    m_grid->verticalScrollBar()->setValue(scroll);
    updateActions();
}

void YoloImageGallery::addTile(const QString& name)
{
    const QFileInfo label(m_dataset.filePath("labels/" + QFileInfo(name).completeBaseName() + ".txt"));
    const QString status = !label.exists() ? tr("Unlabeled") : label.size() ? tr("Labeled") : tr("Background");
    auto* item = new QListWidgetItem(tr("%1 · %2").arg(m_grid->count() + 1).arg(status), m_grid);
    item->setSizeHint({160,128});
    item->setData(Qt::UserRole, name);
    item->setToolTip(name);
}

void YoloImageGallery::populate()
{
    m_grid->clear();
    const int view = m_filter->currentIndex();
    if (view == Trash) {
        auto names = m_trashed.values();
        names.sort();
        for (const auto& name : names) addTile(name);
    } else {
        for (const auto& name : m_names)
            if (!m_trashed.contains(name) && m_excluded.contains(name) == (view == Excluded)) addTile(name);
    }
    updateActions();
}

void YoloImageGallery::appendImage(const QString& name)
{
    m_names.append(name);
    if (m_filter->currentIndex() == Included) addTile(name);
    updateActions();
}

void YoloImageGallery::setLabelingAvailable(bool enabled)
{
    if (m_labelingAvailable == enabled) return;
    m_labelingAvailable = enabled;
    updateActions();
}

void YoloImageGallery::updateActions()
{
    const int view = m_filter->currentIndex();
    const int selected = m_grid->selectedItems().size();
    m_action->setText(view == Included ? tr("Exclude") : tr("Restore"));
    m_action->setToolTip(view == Trash ? tr("Return the selected images and labels to their previous view.") :
                         view == Excluded ? tr("Return selected images and labels to the dataset.") :
                         tr("Keep selected images and labels in Excluded. Omit them from training."));
    UiTheme::setControlRole(m_delete, view == Trash ? QStringLiteral("danger") : QString());
    UiTheme::setControlRole(m_bulk, view == Trash ? QStringLiteral("danger") : QStringLiteral("warning"));
    m_delete->setText(view == Trash ? tr("Delete selected…") : tr("Move to Trash"));
    m_delete->setToolTip(view == Trash ? tr("Permanently delete the selected images and their labels (Delete).") :
                                       tr("Move the selected images and labels to the dataset Trash (Delete)."));
    m_delete->setEnabled(selected > 0);
    m_bulk->setVisible(view != Included);
    m_bulk->setEnabled(m_grid->count() > 0);
    m_bulk->setText(view == Trash ? tr("Empty Trash…") : tr("Trash all excluded"));
    m_bulk->setToolTip(view == Trash ? tr("Permanently delete every image and label in Trash.") :
                                     tr("Move every excluded image to Trash in one step."));
    m_action->setEnabled(selected > 0);
    m_label->setVisible(view == Included);
    m_label->setEnabled(m_labelingAvailable && selected == 1);
    m_count->setText(selected ? tr("%1 of %2 selected").arg(selected).arg(m_grid->count())
                              : tr("%1 images").arg(m_grid->count()));
}
