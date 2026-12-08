#include "ActivityPanel.h"
#include "UiTheme.h"
#include <QCheckBox>
#include <QComboBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QScrollBar>
#include <QSettings>
#include <QSplitter>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
class ActivitySummary : public QToolButton
{
protected:
    void paintEvent(QPaintEvent*) override
    {
        QStyleOptionToolButton options;
        initStyleOption(&options);
        const auto area = rect().adjusted(6, 0, -6, 0);
        const auto label = fontMetrics().elidedText(text(), Qt::ElideRight, area.width());
        options.text.clear();
        QStylePainter painter(this);
        painter.drawComplexControl(QStyle::CC_ToolButton, options);
        painter.drawItemText(area, Qt::AlignLeading | Qt::AlignVCenter, options.palette,
                             isEnabled(), label, QPalette::ButtonText);
    }
};

enum { EntryRole = Qt::UserRole, PendingRole, CountRole };
ActivityEntry entryOf(QTreeWidgetItem* item)
{
    return item->data(0, EntryRole).value<ActivityEntry>();
}
QString linkText(const ActivityEntry& entry)
{
    if (!entry.device.isEmpty()) return QObject::tr("Open device");
    if (entry.worker >= 0 && entry.line > 0) return QObject::tr("Go to line %1").arg(entry.line);
    return {};
}
}

ActivityPanel::ActivityPanel(QWidget* workspace, QWidget* parent) : QWidget(parent)
{
    setObjectName("activityPanel");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    splitter = new QSplitter(Qt::Vertical, this);
    splitter->setChildrenCollapsible(false);
    layout->addWidget(splitter, 1);
    splitter->addWidget(workspace);
    history = new QWidget(splitter);
    history->setObjectName("activityHistory");
    auto* column = new QVBoxLayout(history);
    column->setContentsMargins(0, 2, 0, 0);
    column->setSpacing(2);
    auto* filters = new QHBoxLayout;
    scope = new QComboBox;
    scope->setObjectName("activityScope");
    scope->addItems({tr("Current project"), tr("All projects")});
    scope->setAccessibleName(tr("Activity scope"));
    device = new QComboBox;
    device->addItem(tr("All devices"), QString());
    device->setAccessibleName(tr("Filter by device"));
    errors = new QCheckBox(tr("Errors only"));
    newer = new QToolButton;
    newer->setToolTip(tr("Scroll to latest activity"));
    filters->addWidget(scope);
    filters->addWidget(device);
    filters->addWidget(errors);
    filters->addStretch();
    filters->addWidget(newer);
    column->addLayout(filters);
    list = new QTreeWidget;
    list->setObjectName("activityEvents");
    list->setAccessibleName(tr("Activity history"));
    list->setHeaderHidden(true);
    list->setColumnCount(4);
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setAlternatingRowColors(true);
    for (int col : {0,1,3}) list->header()->setSectionResizeMode(col, QHeaderView::ResizeToContents);
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    column->addWidget(list);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(4);
    toggle = new QToolButton;
    toggle->setObjectName("activityToggle");
    toggle->setText(tr("Activity"));
    toggle->setCheckable(true);
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    summary = new ActivitySummary;
    summary->setObjectName("activitySummary");
    summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    action = new QToolButton;
    action->setObjectName("activityAction");
    for (auto* button : {toggle, summary, action, newer})
        UiTheme::setControlRole(button, "quiet");
    row->addWidget(toggle);
    row->addWidget(summary, 1);
    row->addWidget(action);
    layout->addLayout(row);
    connect(toggle, &QToolButton::toggled, this, &ActivityPanel::setExpanded);
    connect(summary, &QToolButton::clicked, toggle, &QToolButton::toggle);
    connect(action, &QToolButton::clicked, this, [this] { openEntry(headline); });
    connect(list, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int col) {
        if (col == 3) openEntry(item);
    });
    connect(list, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) { openEntry(item); });
    connect(splitter, &QSplitter::splitterMoved, this, [this] {
        if (!history->isHidden()) QSettings().setValue("Activity/Height", history->height());
    });
    connect(scope, &QComboBox::currentIndexChanged, this, &ActivityPanel::refresh);
    connect(device, &QComboBox::currentIndexChanged, this, &ActivityPanel::refresh);
    connect(errors, &QCheckBox::toggled, this, &ActivityPanel::refresh);
    connect(list->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (value == list->verticalScrollBar()->maximum()) {
            unseen = 0;
            newer->hide();
        }
    });
    connect(newer, &QToolButton::clicked, this, &ActivityPanel::followLatest);
    connect(&ActivityLog::instance(), &ActivityLog::recorded, this, &ActivityPanel::append);
    connect(&ActivityLog::instance(), &ActivityLog::resolved, this,
            [this](const QString& project, const QString& id, int worker, bool validationOnly) {
        for (int i = 0; i < list->topLevelItemCount(); ++i) {
            auto* item = list->topLevelItem(i);
            const auto e = entryOf(item);
            if (e.project == project && e.device == id && e.worker == worker && (!validationOnly || e.validation)
                && item->data(0, PendingRole).toBool())
                item->setData(0, PendingRole, false);
        }
        updateHeader();
    });
    setExpanded(false);
    updateHeader();
}

ActivityPanel::~ActivityPanel()
{
    // Project widgets can publish shutdown events as the splitter destroys its children.
    disconnect(&ActivityLog::instance(), nullptr, this, nullptr);
}

void ActivityPanel::setExpanded(bool expanded)
{
    if (!expanded && history->isVisible())
        QSettings().setValue("Activity/Height", history->height());
    history->setVisible(expanded);
    toggle->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
    toggle->setToolTip(expanded ? tr("Hide activity history") : tr("Show activity history"));
    if (expanded) {
        const int height = qBound(90, QSettings().value("Activity/Height", 180).toInt(),
                                  qMax(90, splitter->height() / 2));
        splitter->setSizes({qMax(1, splitter->height() - height), height});
        followLatest();
    } else newer->hide();
}
void ActivityPanel::setProject(const QString& project)
{
    if (currentProject == project) return;
    currentProject = project;
    refresh();
}
bool ActivityPanel::matches(const ActivityEntry& e) const
{
    return (scope->currentIndex() == 1 || e.project.isEmpty() || e.project == currentProject)
        && (!errors->isChecked() || e.error)
        && (device->currentIndex() == 0 || device->currentData().toString() == e.device);
}
void ActivityPanel::refresh()
{
    for (int i = 0; i < list->topLevelItemCount(); ++i) {
        auto* item = list->topLevelItem(i);
        item->setHidden(!matches(entryOf(item)));
    }
    followLatest();
    updateHeader();
}
void ActivityPanel::updateHeader()
{
    headline = nullptr;
    for (int i = list->topLevelItemCount()-1; i >= 0; --i) {
        auto* item = list->topLevelItem(i);
        if (item->isHidden()) continue;
        if (item->data(0, PendingRole).isValid() && !item->data(0, PendingRole).toBool()) continue;
        if (!headline) headline = item;
        if (item->data(0, PendingRole).toBool()) { headline = item; break; }
    }
    const auto entry = headline ? entryOf(headline) : ActivityEntry{};
    const QString text = headline ? headline->text(0) + "   " + headline->text(1) + "   " + headline->text(2) : tr("No activity");
    summary->setText(text.simplified());
    summary->setToolTip(text);
    UiTheme::setStatusRole(summary, entry.error ? "danger" : "muted");
    action->setText(linkText(entry));
    action->setVisible(entry.hasTarget());
    action->setToolTip(entry.message);
}
void ActivityPanel::append(const ActivityEntry& e)
{
    if (e.message.trimmed().isEmpty()) return;
    if (!e.device.isEmpty() && device->findData(e.device) < 0) device->addItem(e.device, e.device);
    const auto* bar = list->verticalScrollBar();
    const bool follow = history->isHidden() || bar->value() >= bar->maximum();
    auto* item = list->topLevelItem(list->topLevelItemCount()-1);
    const auto prev = item ? entryOf(item) : ActivityEntry{};
    const bool repeat = item && prev.message == e.message && prev.project == e.project
        && prev.device == e.device && prev.worker == e.worker && prev.file == e.file
        && prev.line == e.line && prev.sourceLine == e.sourceLine && prev.error == e.error && prev.validation == e.validation;
    if (!repeat) {
        if (list->topLevelItemCount() >= 500) {
            int oldest = 0;
            while (oldest < list->topLevelItemCount() && list->topLevelItem(oldest)->data(0, PendingRole).toBool())
                ++oldest;
            delete list->takeTopLevelItem(oldest < list->topLevelItemCount() ? oldest : 0);
        }
        item = new QTreeWidgetItem(list);
    }
    const int count = item->data(0, CountRole).toInt() + 1;
    item->setData(0, EntryRole, QVariant::fromValue(e));
    item->setData(0, CountRole, count);
    item->setData(0, PendingRole, e.error && e.hasTarget() ? QVariant(true) : QVariant());
    item->setText(0, e.time.toString("HH:mm:ss"));
    QString source = e.project;
    if (!e.device.isEmpty()) source += " / " + e.device;
    if (e.worker >= 0) source += tr(" / Worker %1").arg(e.worker + 1);
    item->setText(1, source);
    QString label = e.error ? tr("Error · %1").arg(e.message) : e.message;
    if (count > 1) label += tr(" ×%1").arg(count);
    item->setText(2, label.simplified());
    item->setToolTip(2, e.message);
    item->setText(3, linkText(e));
    item->setHidden(!matches(e));
    if (!item->isHidden()) {
        if (follow) followLatest();
        else { newer->setText(tr("%1 new ↓").arg(++unseen)); newer->show(); }
    }
    updateHeader();
}
void ActivityPanel::followLatest()
{
    unseen = 0;
    newer->hide();
    if (!history->isHidden()) list->scrollToBottom();
}
void ActivityPanel::openEntry(QTreeWidgetItem* item)
{
    if (!item) return;
    const auto e = entryOf(item);
    if (e.hasTarget()) emit navigate(e);
}
