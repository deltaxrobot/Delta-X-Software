#include "DetectorToolsDialog.h"

#include "ColorSampleView.h"
#include "ImageUnity.h"
#include "UiTheme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <limits>
#include <utility>

DetectorToolsDialog::DetectorToolsDialog(const QString& profile, QVector<DetectorTools::Tool> tools,
                                         int nextId, const QRectF& savedRoi, Host host,
                                         QWidget* parent)
    : QDialog(parent), m_host(std::move(host)), m_draft(std::move(tools)), m_nextId(nextId)
{
    setObjectName(QStringLiteral("detectorToolsEditor"));
    setWindowTitle(tr("Detector Tools — %1").arg(profile));
    resize(900, 610);
    auto* root = new QVBoxLayout(this);
    auto* toolbar = new QHBoxLayout;
    m_capture = new QPushButton(tr("Capture image"), this);
    m_capture->setObjectName(QStringLiteral("detectorToolsCapture"));
    m_sample = new QPushButton(tr("Sample color and size"), this);
    m_sample->setObjectName(QStringLiteral("detectorToolsSample"));
    m_sample->setCheckable(true);
    m_test = new QPushButton(tr("Test tools"), this);
    m_test->setObjectName(QStringLiteral("detectorToolsTest"));
    for (auto* button : {m_capture, m_sample, m_test})
        toolbar->addWidget(button);
    toolbar->addStretch();
    root->addLayout(toolbar);

    auto* roiRow = new QHBoxLayout;
    m_roiEnabled = new QCheckBox(tr("Pick ROI (mm)"), this);
    m_roiEnabled->setObjectName(QStringLiteral("detectorToolsRoi"));
    m_roiEnabled->setToolTip(tr("Detect whole parts inside these calibrated work XY bounds. The "
                                "full camera image stays visible."));
    roiRow->addWidget(m_roiEnabled);
    auto coordinate = [&](const QString& label, double initial)
    {
        auto* field = new QDoubleSpinBox(this);
        field->setRange(-100000, 100000);
        field->setDecimals(2);
        field->setPrefix(label + " ");
        field->setAccessibleName(label);
        field->setValue(initial);
        field->setEnabled(savedRoi.isValid());
        connect(m_roiEnabled, &QCheckBox::toggled, field, &QWidget::setEnabled);
        roiRow->addWidget(field);
        return field;
    };
    m_minX = coordinate(tr("Min X"), savedRoi.left());
    m_maxX = coordinate(tr("Max X"), savedRoi.right());
    m_minY = coordinate(tr("Min Y"), savedRoi.top());
    m_maxY = coordinate(tr("Max Y"), savedRoi.bottom());
    m_roiEnabled->setChecked(savedRoi.isValid());
    root->addLayout(roiRow);

    auto* content = new QHBoxLayout;
    m_view = new ColorSampleView(true, this);
    m_view->setAccessibleName(tr("Detector sample image"));
    content->addWidget(m_view, 1);
    auto* side = new QVBoxLayout;
    content->addLayout(side);
    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("detectorToolsList"));
    m_list->setAccessibleName(tr("Detector tools and type IDs"));
    m_list->setMinimumWidth(245);
    side->addWidget(m_list, 1);
    auto* manage = new QHBoxLayout;
    m_add = new QPushButton(tr("Add tool"), this);
    m_add->setObjectName(QStringLiteral("detectorToolsAdd"));
    m_remove = new QPushButton(tr("Remove"), this);
    m_remove->setObjectName(QStringLiteral("detectorToolsRemove"));
    manage->addWidget(m_add);
    manage->addWidget(m_remove);
    side->addLayout(manage);
    m_form = new QFormLayout;
    side->addLayout(m_form);
    m_enabled = new QCheckBox(tr("Enabled"), this);
    m_enabled->setObjectName(QStringLiteral("detectorToolsEnabled"));
    m_form->addRow(m_enabled);
    m_name = new QLineEdit(this);
    m_name->setObjectName(QStringLiteral("detectorToolsName"));
    m_name->setMaxLength(48);
    m_form->addRow(tr("Name"), m_name);
    m_method = new QComboBox(this);
    m_method->setObjectName(QStringLiteral("detectorToolsMethod"));
    m_method->addItems({tr("Color Blob"), tr("Intensity Blob"), tr("Circle")});
    m_form->addRow(tr("Method"), m_method);
    auto number = [&](const QString& label, const char* objectName, int min, int max)
    {
        auto* value = new QSpinBox(this);
        value->setObjectName(QLatin1String(objectName));
        value->setRange(min, max);
        value->setKeyboardTracking(false);
        m_form->addRow(label, value);
        return value;
    };
    m_tolerance = number(tr("Size tolerance (%)"), "detectorToolsTolerance", 5, 100);
    m_threshold = number(tr("Threshold"), "detectorToolsThreshold", 0, 255);
    m_dark = new QCheckBox(tr("Find dark blobs"), this);
    m_dark->setObjectName(QStringLiteral("detectorToolsDark"));
    m_form->addRow(m_dark);
    m_minRadius = number(tr("Min. radius (px)"), "detectorToolsMinRadius", 2, 2000);
    m_maxRadius = number(tr("Max. radius (px)"), "detectorToolsMaxRadius", 3, 2001);
    m_edge = number(tr("Edge threshold"), "detectorToolsEdge", 1, 1000);
    m_votes = number(tr("Center threshold"), "detectorToolsVotes", 1, 1000);
    root->addLayout(content, 1);
    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("detectorToolsStatus"));
    m_status->setWordWrap(true);
    root->addWidget(m_status);
    auto* actions = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    auto* help = actions->addButton(QDialogButtonBox::Help);
    m_save = actions->button(QDialogButtonBox::Save);
    UiTheme::setControlRole(m_save, QStringLiteral("primary"));
    root->addWidget(actions);
    for (auto* button : findChildren<QPushButton*>())
        button->setAutoDefault(false);
    UiTheme::prepareForm(this);
    connect(help, &QPushButton::clicked, this, &DetectorToolsDialog::showGuide);

    m_timeout.setSingleShot(true);
    for (auto* field : {m_minX, m_maxX, m_minY, m_maxY})
        connect(field, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                &DetectorToolsDialog::refresh);
    connect(m_roiEnabled, &QCheckBox::toggled, this, &DetectorToolsDialog::refresh);
    connect(m_list, &QListWidget::currentRowChanged, this, &DetectorToolsDialog::choose);
    connect(m_add, &QPushButton::clicked, this,
            [this]
            {
                DetectorTools::Tool tool;
                tool.id = m_nextId++;
                tool.label = tr("Type %1").arg(tool.id);
                m_draft << tool;
                rebuild(m_draft.size() - 1);
                m_status->setText(tr("Sample one whole object before testing or saving."));
                m_name->setFocus();
                m_name->selectAll();
            });
    connect(m_remove, &QPushButton::clicked, this,
            [this]
            {
                if (m_activeRow < 0)
                    return;
                m_draft.removeAt(m_activeRow);
                rebuild(qMin(m_activeRow, int(m_draft.size()) - 1));
                m_status->setText(m_draft.isEmpty() ? tr("Add a tool to start.") : QString());
            });
    connect(m_enabled, &QCheckBox::toggled, this, &DetectorToolsDialog::edit);
    connect(m_name, &QLineEdit::textEdited, this, &DetectorToolsDialog::edit);
    connect(m_method, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &DetectorToolsDialog::edit);
    connect(m_dark, &QCheckBox::toggled, this, &DetectorToolsDialog::edit);
    for (auto* field : {m_tolerance, m_threshold, m_minRadius, m_maxRadius, m_edge, m_votes})
        connect(field, qOverload<int>(&QSpinBox::valueChanged), this, &DetectorToolsDialog::edit);
    connect(m_sample, &QPushButton::toggled, this,
            [this](bool checked)
            {
                if (checked)
                {
                    m_view->setFrame(m_pictured);
                    m_status->setText(
                        tr("Box one whole object, with a little background around it."));
                }
                m_view->setSamplingEnabled(checked && m_sample->isEnabled());
            });
    connect(m_view, &ColorSampleView::boxSelected, this,
            [this](const QRect& box)
            {
                if (busy() || !m_sample->isChecked() || m_activeRow < 0)
                    return;
                m_sampler.setFuture(QtConcurrent::run(
                    [image = m_image, box, tool = m_draft[m_activeRow]]() mutable
                    {
                        try
                        {
                            if (DetectorTools::sample(tool, image, box))
                                return tool;
                        }
                        catch (const std::exception&)
                        {
                        }
                        tool.id = 0;
                        return tool;
                    }));
                m_status->setText(tr("Sampling…"));
                refresh();
            });
    connect(&m_sampler, &QFutureWatcherBase::finished, this,
            [this]
            {
                const auto tool = m_sampler.result();
                if (tool.id > 0 && m_activeRow >= 0 && m_draft[m_activeRow].id == tool.id)
                {
                    m_draft[m_activeRow] = tool;
                    m_status->setText(
                        tr("Sample saved in this tool. Test tools to check the result."));
                }
                else
                {
                    m_status->setText(
                        tr("No clear sample. Box one whole object with visible background."));
                }
                refresh();
            });
    connect(m_test, &QPushButton::clicked, this,
            [this]
            {
                const auto region = m_host.pickRoiPixels(pickRoi());
                m_tester.setFuture(
                    QtConcurrent::run([image = m_image, draft = m_draft, region]
                                      { return DetectorTools::run(image, draft, region); }));
                m_status->setText(tr("Testing…"));
                refresh();
            });
    connect(&m_tester, &QFutureWatcherBase::finished, this, &DetectorToolsDialog::showTestResult);
    connect(&m_timeout, &QTimer::timeout, this,
            [this] { failure(tr("No image received. Try Capture image again.")); });
    connect(m_capture, &QPushButton::clicked, this, &DetectorToolsDialog::takeImage);
    connect(actions, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(actions, &QDialogButtonBox::rejected, this, &QDialog::reject);
    rebuild(m_draft.isEmpty() ? -1 : 0);
}

QRectF DetectorToolsDialog::pickRoi() const
{
    return m_roiEnabled->isChecked() ? QRectF(QPointF(m_minX->value(), m_minY->value()),
                                              QPointF(m_maxX->value(), m_maxY->value()))
                                     : QRectF();
}

bool DetectorToolsDialog::canSave() const
{
    return m_host.available() && !busy() && ready();
}

bool DetectorToolsDialog::busy() const
{
    return m_request || m_sampler.isRunning() || m_tester.isRunning();
}

bool DetectorToolsDialog::ready() const
{
    if (m_roiEnabled->isChecked() && m_host.pickRoiPixels(pickRoi()).isEmpty())
        return false;
    bool any = false;
    for (const auto& tool : m_draft)
    {
        if (!tool.enabled)
            continue;
        any = true;
        if (tool.label.trimmed().isEmpty())
            return false;
        if (tool.method == DetectorTools::Tool::Circle && tool.maxRadius <= tool.minRadius)
            return false;
        if (tool.method == DetectorTools::Tool::Blob && tool.mask.isEmpty())
            return false;
    }
    return any;
}

void DetectorToolsDialog::refresh()
{
    const bool idle = !busy() && m_host.available();
    const bool selected = m_activeRow >= 0 && m_activeRow < m_draft.size();
    const bool color = selected && m_method->currentIndex() == 0;
    const bool intensity = selected && m_method->currentIndex() == 1;
    const bool circle = selected && m_method->currentIndex() == 2;
    auto show = [&](QWidget* field, bool visible)
    {
        field->setVisible(visible);
        field->setEnabled(idle);
        if (auto* caption = m_form->labelForField(field))
            caption->setVisible(visible);
    };
    show(m_name, selected);
    show(m_method, selected);
    show(m_enabled, selected);
    show(m_tolerance, color);
    show(m_threshold, intensity);
    show(m_dark, intensity);
    for (auto* field : {m_minRadius, m_maxRadius, m_edge, m_votes})
        show(field, circle);
    m_list->setEnabled(idle);
    m_add->setEnabled(idle && m_draft.size() < DetectorTools::MaxTools &&
                      m_nextId < std::numeric_limits<int>::max());
    m_remove->setEnabled(idle && selected);
    m_capture->setEnabled(idle);
    m_sample->setEnabled(idle && color && !m_image.empty());
    m_test->setEnabled(idle && ready() && !m_image.empty());
    m_save->setEnabled(idle && ready());
    if (!m_sample->isEnabled())
        m_sample->setChecked(false);
    m_view->setSamplingEnabled(m_sample->isEnabled() && m_sample->isChecked());
}

QString DetectorToolsDialog::itemText(const DetectorTools::Tool& tool) const
{
    return QStringLiteral("%1 · %2%3")
        .arg(tool.id)
        .arg(tool.label, tool.enabled ? QString() : tr(" (off)"));
}

void DetectorToolsDialog::choose(int row)
{
    m_activeRow = row;
    if (row >= 0 && row < m_draft.size())
    {
        m_loading = true;
        const auto& tool = m_draft[row];
        m_name->setText(tool.label);
        m_enabled->setChecked(tool.enabled);
        m_method->setCurrentIndex(tool.method == DetectorTools::Tool::Circle ? 2
                                  : tool.mask.size() == 1                    ? 1
                                                                             : 0);
        m_tolerance->setValue(tool.size.tolerance);
        m_threshold->setValue(tool.mask.size() == 1 ? tool.mask[0] : 128);
        m_dark->setChecked(tool.inverted);
        m_minRadius->setValue(tool.minRadius);
        m_maxRadius->setValue(tool.maxRadius);
        m_edge->setValue(tool.edge);
        m_votes->setValue(tool.votes);
        m_loading = false;
    }
    m_sample->setChecked(false);
    m_view->clearBox();
    refresh();
}

void DetectorToolsDialog::rebuild(int row)
{
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    for (const auto& tool : m_draft)
        m_list->addItem(itemText(tool));
    m_list->setCurrentRow(row);
    choose(row);
}

void DetectorToolsDialog::edit()
{
    if (m_loading || m_activeRow < 0 || m_activeRow >= m_draft.size())
        return;
    auto& tool = m_draft[m_activeRow];
    tool.label = m_name->text();
    tool.enabled = m_enabled->isChecked();
    tool.method =
        m_method->currentIndex() == 2 ? DetectorTools::Tool::Circle : DetectorTools::Tool::Blob;
    if (m_method->currentIndex() == 1)
    {
        tool.mask = {m_threshold->value()};
        tool.inverted = m_dark->isChecked();
        tool.size = {};
    }
    else if (tool.mask.size() == 1)
    {
        tool.mask.clear();
        tool.inverted = false;
    }
    tool.size.tolerance = m_tolerance->value();
    tool.minRadius = m_minRadius->value();
    tool.maxRadius = m_maxRadius->value();
    tool.edge = m_edge->value();
    tool.votes = m_votes->value();
    m_list->item(m_activeRow)->setText(itemText(tool));
    if (!m_pictured.isNull())
        m_view->setFrame(m_pictured);
    m_status->setText(m_method->currentIndex() == 0 && tool.mask.isEmpty()
                          ? tr("Sample one whole object before testing or saving.")
                          : QString());
    refresh();
}

void DetectorToolsDialog::showTestResult()
{
    const auto result = m_tester.result();
    QPixmap display = m_pictured;
    QPainter painter(&display);
    painter.setPen(QPen(QColor("#23c9c0"), 2, Qt::DashLine));
    painter.drawPolygon(m_host.pickRoiPixels(pickRoi()));
    int accepted = 0, ambiguous = 0;
    for (qsizetype i = 0; i < result.objects.size(); ++i)
    {
        const auto& object = result.objects[i];
        if (object.type < 0)
            ++ambiguous;
        else
            ++accepted;
        painter.setPen(QPen(Qt::black, 4));
        painter.drawPolygon(result.outlines[i]);
        painter.setPen(QPen(object.type < 0 ? Qt::yellow : Qt::cyan, 2));
        painter.drawPolygon(result.outlines[i]);
        const auto point = result.outlines[i].boundingRect().topLeft() + QPointF(0, -3);
        painter.setPen(QPen(Qt::black));
        painter.drawText(point + QPointF(1, 1), object.label);
        painter.setPen(QPen(Qt::white));
        painter.drawText(point, object.label);
    }
    painter.end();
    m_view->setFrame(display);
    m_status->setText(result.error.isEmpty()
                          ? tr("%1 detected · %2 ambiguous").arg(accepted).arg(ambiguous)
                          : result.error);
    refresh();
}

void DetectorToolsDialog::failure(const QString& reason)
{
    m_request = 0;
    m_timeout.stop();
    m_status->setText(reason);
    refresh();
}

void DetectorToolsDialog::takeImage()
{
    if (!m_host.available() || busy())
        return;
    m_request = m_host.captureImage();
    m_status->setText(tr("Capturing image…"));
    m_timeout.start(CaptureTimeoutMs);
    refresh();
}

void DetectorToolsDialog::imageReady(quint64 request, const QPixmap& frame)
{
    if (!m_request || request != m_request)
        return;
    m_pictured = frame;
    m_image = ImageTool::QImageToCvMat(frame.toImage());
    m_view->setFrame(m_pictured);
    failure(m_draft.isEmpty() ? tr("Add a tool to start.") : QString());
}

void DetectorToolsDialog::imageFailed(quint64 request, const QString& reason)
{
    if (m_request && request == m_request)
        failure(reason);
}

void DetectorToolsDialog::showGuide()
{
    QFile guide(QStringLiteral(":/docs/detector-tools.md"));
    if (!guide.open(QIODevice::ReadOnly))
        return;
    QDialog reader(this);
    reader.setWindowTitle(tr("Detector Tools Guide"));
    reader.resize(720, 570);
    auto* layout = new QVBoxLayout(&reader);
    auto* body = new QTextBrowser(&reader);
    body->setMarkdown(QString::fromUtf8(guide.readAll()));
    layout->addWidget(body);
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, &reader);
    connect(close, &QDialogButtonBox::rejected, &reader, &QDialog::reject);
    layout->addWidget(close);
    reader.exec();
}
