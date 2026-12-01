#include "FilterWindow.h"

#include "ColorSampleView.h"
#include "ImageUnity.h"
#include "UiTheme.h"
#include "VariableManager.h"
#include "ui_FilterWindow.h"

#include <QDialogButtonBox>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSpinBox>
#include <QThread>
#include <QToolButton>
#include <utility>

FilterWindow::FilterWindow(QWidget* parent, QString projectName)
    : QDialog(parent), ui(new Ui::FilterWindow), m_project(std::move(projectName))
{
    ui->setupUi(this);
    setWindowTitle(tr("Object Filter"));
    setMinimumSize(700, 395);
    resize(1010, 590);
    m_sliders = {ui->hsminH, ui->hsmaxH, ui->hsminS, ui->hsmaxS, ui->hsminV, ui->hsmaxV};
    m_values = {ui->lbminH, ui->lbmaxH, ui->lbminS, ui->lbmaxS, ui->lbminV, ui->lbmaxV};
    for (int i : {0, 1})
        m_sliders[i]->setMaximum(179);
    m_sliders[0]->setToolTip(tr("H goes from 0 to 179. A minimum above the maximum wraps through red."));
    ui->groupBox->setTitle(tr("HSV range"));
    ui->label_7->setText(tr("Preset"));
    ui->cbObjectType->removeItem(ui->cbObjectType->count() - 1); // The old '+' item had no action.
    ui->cbObjectType->setToolTip(tr("Saved filter presets for this detector. Only one is active."));
    ui->controlsFrame->setMaximumWidth(246);
    ui->verticalLayout->setSpacing(6);
    ui->verticalLayout->insertWidget(1, ui->cbInvert);
    ui->horizontalLayout->removeWidget(ui->controlsFrame);
    ui->horizontalLayout->removeWidget(ui->previewFrame);
    ui->controlsFrame->hide();
    ui->previewFrame->hide();

    auto* main = new QVBoxLayout;
    ui->horizontalLayout->addLayout(main);
    auto* top = new QHBoxLayout;
    m_capture = new QPushButton(tr("Capture image"), this);
    m_capture->setObjectName("colorFilterCapture");
    auto* advanced = new QToolButton(this);
    advanced->setText(tr("Manual controls"));
    advanced->setCheckable(true);
    top->addWidget(m_capture);
    m_matchSize = new QCheckBox(tr("Match size"), this);
    m_matchSize->setObjectName("objectFilterMatchSize");
    m_matchSize->setToolTip(tr("Also match the short and long sides of the sampled object, in processed image pixels."));
    m_sizeSummary = new QLabel(this);
    m_sizeSummary->setObjectName("objectFilterSizeSummary");
    top->addWidget(m_matchSize);
    top->addWidget(m_sizeSummary);
    top->addStretch();
    top->addWidget(advanced);
    main->addLayout(top);

    auto* panels = new QHBoxLayout;
    m_source = new ColorSampleView(true, this);
    m_source->setObjectName("colorFilterSource");
    m_mask = new ColorSampleView(false, this);
    m_mask->setObjectName("colorFilterMask");
    const auto addPanel = [this, panels](const QString& label, ColorSampleView* pane) {
        auto* column = new QVBoxLayout;
        column->addWidget(new QLabel(label, this));
        column->addWidget(pane, 1);
        panels->addLayout(column, 1);
    };
    addPanel(tr("Source"), m_source);
    addPanel(tr("Mask"), m_mask);
    panels->addWidget(ui->controlsFrame);
    m_sizeTolerance = new QSpinBox(this);
    m_sizeTolerance->setObjectName("objectFilterSizeTolerance");
    m_sizeTolerance->setRange(5, 75);
    m_sizeTolerance->setPrefix(tr("Size ±"));
    m_sizeTolerance->setSuffix(QStringLiteral("%"));
    m_sizeTolerance->setKeyboardTracking(false);
    m_sizeTolerance->setAccessibleName(tr("Size tolerance in percent"));
    m_sizeTolerance->setToolTip(tr("Allowed variation on each side, with at least 2 pixels of tolerance."));
    ui->verticalLayout->insertWidget(2, m_sizeTolerance);
    main->addLayout(panels, 1);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setObjectName("colorFilterStatus");
    main->addWidget(m_status);

    auto* actions = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_apply = actions->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
    m_apply->setObjectName("colorFilterApply");
    UiTheme::setControlRole(m_apply, QStringLiteral("primary"));
    main->addWidget(actions);
    for (auto* button : findChildren<QPushButton*>())
        button->setAutoDefault(false);
    UiTheme::prepareForm(this);

    qRegisterMetaType<cv::Mat>("cv::Mat");
    qRegisterMetaType<ColorMask::ObjectSize>();
    m_thread = new QThread(this);
    auto* worker = new FilterWork;
    worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(this, &FilterWindow::requestPreview, worker, &FilterWork::Preview);
    connect(this, &FilterWindow::requestSample, worker, &FilterWork::Sample);
    connect(worker, &FilterWork::PreviewReady, this, [this](quint64 ticket, const cv::Mat& mask) {
        if (ticket != m_previewTicket)
            return;
        m_hasMask = !mask.empty();
        m_mask->setFrame(ImageTool::cvMatToQPixmap(mask));
        if (!m_hasMask)
            m_status->setText(tr("This image could not be filtered. Capture another frame."));
        refreshControls();
    });
    connect(worker, &FilterWork::SampleReady, this, [this](quint64 ticket, const QList<int>& values, QSizeF measured) {
        if (ticket != m_sampleTicket)
            return;
        m_sampling = false;
        m_sampleUnclear = values.size() != 6;
        if (m_sampleUnclear) {
            m_status->setText(tr("No clear sample. Box one object and leave some background visible."));
            refreshControls();
            return;
        }
        {
            const QScopedValueRollback<bool> block(m_loading, true);
            for (int i = 0; i < int(m_sliders.size()); ++i)
                m_sliders[i]->setValue(values[i]);
            ui->cbInvert->setChecked(false);
        }
        m_algorithm = FilterWork::HSV;
        m_measuredSize.sides = measured;
        m_measuredSize.frameSize = {m_image.cols, m_image.rows};
        m_triedSize = true;
        if (m_matchSize->isChecked() && sizeNeedsSample())
            m_status->setText(tr("Color sampled. Box the whole object to match its size, or turn off Match size."));
        else
            m_status->setText(m_matchSize->isChecked() ? tr("Sampled color and size. Matching objects are white.")
                                                       : tr("Sampled color. Matching pixels are white."));
        updatePreview();
    });
    m_thread->start();

    connect(advanced, &QToolButton::toggled, ui->controlsFrame, &QWidget::setVisible);
    connect(m_capture, &QPushButton::clicked, this, &FilterWindow::captureRequested);
    connect(actions, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_apply, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_source, &ColorSampleView::boxSelected, this, &FilterWindow::sampleColor);
    connect(m_matchSize, &QCheckBox::toggled, this, [this] {
        if (m_loading)
            return;
        m_status->setText(sizeNeedsSample() ? tr("Box the whole object to match its size.") :
            sizeFilter().isValid() ? tr("Matching objects are white.") :
            tr("Matching colors are white. Drag on Source to sample an object."));
        updatePreview();
    });
    connect(m_sizeTolerance, qOverload<int>(&QSpinBox::valueChanged), this, [this] {
        if (!m_loading)
            updatePreview();
    });
    const auto manualChanged = [this](int algorithm) {
        if (m_loading)
            return;
        m_algorithm = algorithm;
        m_sampleUnclear = false;
        m_status->setText(tr("Manual settings. Drag on Source to sample another object."));
        updatePreview();
    };
    for (auto* slider : m_sliders) {
        slider->setTracking(false);
        connect(slider, &QSlider::valueChanged, this, [manualChanged] { manualChanged(FilterWork::HSV); });
    }
    ui->hsThreshold->setTracking(false);
    ui->hsBlurSize->setTracking(false);
    connect(ui->hsThreshold, &QSlider::valueChanged, this, [manualChanged] { manualChanged(FilterWork::THRESHOLD); });
    connect(ui->hsBlurSize, &QSlider::valueChanged, this, [this, manualChanged] { manualChanged(m_algorithm); });
    connect(ui->cbInvert, &QCheckBox::toggled, this, [this, manualChanged] { manualChanged(m_algorithm); });
    connect(ui->cbObjectType, qOverload<int>(&QComboBox::activated), this, [this] {
        loadSettings();
        m_sampleUnclear = false;
        m_source->clearBox();
        m_status->setText(tr("Preset loaded. Drag on Source to sample an object."));
        updatePreview();
    });
    ResetDraft();
}

FilterWindow::~FilterWindow()
{
    m_thread->quit();
    m_thread->wait();
    delete ui;
}

void FilterWindow::SetProfile(const QString& profile)
{
    if (profile.isEmpty() || profile == m_profile)
        return;
    m_profile = profile;
    ResetDraft();
    RequestValue();
}

QString FilterWindow::settingsKey() const
{
    return QStringLiteral("%1.filter%2.").arg(m_profile, ui->cbObjectType->currentText());
}

void FilterWindow::ResetDraft()
{
    ui->cbObjectType->setCurrentIndex(qBound(0,
        VariableManager::instance().getVarScoped(m_project, m_profile + ".ActiveColorFilter", 0).toInt(),
        ui->cbObjectType->count()-1));
    loadSettings();
    SetImage({});
}

void FilterWindow::loadSettings()
{
    const QScopedValueRollback<bool> block(m_loading, true);
    auto& vars = VariableManager::instance();
    const auto key = settingsKey();
    const auto values = vars.getVarScoped(m_project, key + "hsvV").toList();
    const std::array<int, 6> initial{0, 179, 0, 255, 0, 255};
    for (int i = 0; i < int(m_sliders.size()); ++i)
        m_sliders[i]->setValue(i < values.size() ? values[i].toInt() : initial[i]);
    ui->hsThreshold->setValue(vars.getVarScoped(m_project, key + "thresV", 100).toInt());
    ui->hsBlurSize->setValue(vars.getVarScoped(m_project, key + "blurV", 1).toInt());
    ui->cbInvert->setChecked(vars.getVarScoped(m_project, key + "invert", false).toBool());
    m_algorithm = vars.getVarScoped(m_project, key + "algorithm").toInt() == FilterWork::HSV
        ? FilterWork::HSV : FilterWork::THRESHOLD;
    const auto size = vars.getVarScoped(m_project, key + "objectSize").toList();
    m_measuredSize = {};
    if (size.size() == 4) {
        m_measuredSize.sides = {size[0].toDouble(), size[1].toDouble()};
        m_measuredSize.frameSize = {size[2].toInt(), size[3].toInt()};
    }
    m_sizeTolerance->setValue(vars.getVarScoped(m_project, key + "sizeTolerance", 25).toInt());
    m_matchSize->setChecked(vars.getVarScoped(m_project, key + "matchSize", true).toBool());
    m_triedSize = false;
}

QList<int> FilterWindow::parameters() const
{
    if (m_algorithm == FilterWork::THRESHOLD)
        return {ui->hsThreshold->value()};
    QList<int> p;
    for (auto* slider : m_sliders)
        p.append(slider->value());
    return p;
}

int FilterWindow::blurSize() const { return ui->hsBlurSize->value() | 1; }

ColorMask::ObjectSize FilterWindow::sizeFilter() const
{
    auto size = m_measuredSize;
    size.tolerance = m_sizeTolerance->value();
    return m_matchSize->isChecked() && size.isValid() ? size : ColorMask::ObjectSize{};
}

bool FilterWindow::sizeNeedsSample() const
{
    if (!m_matchSize->isChecked())
        return false;
    const auto size = sizeFilter();
    return (m_triedSize && !size.isValid()) ||
           (size.isValid() && !m_image.empty() && size.frameSize != QSize(m_image.cols, m_image.rows));
}

void FilterWindow::RequestValue()
{
    emit filterChanged(parameters(), ui->cbInvert->isChecked(), blurSize(), sizeFilter());
}

void FilterWindow::Commit()
{
    const auto key = settingsKey();
    QVariantList values;
    for (auto* slider : m_sliders)
        values.append(slider->value());
    auto& vars = VariableManager::instance();
    const QVariantList size{m_measuredSize.sides.width(), m_measuredSize.sides.height(),
                            m_measuredSize.frameSize.width(), m_measuredSize.frameSize.height()};
    vars.updateBatchScoped(m_project, {{key + "hsvV", values}, {key + "thresV", ui->hsThreshold->value()},
        {key + "blurV", blurSize()}, {key + "invert", ui->cbInvert->isChecked()},
        {key + "objectSize", size}, {key + "matchSize", m_matchSize->isChecked()},
        {key + "sizeTolerance", m_sizeTolerance->value()},
        {key + "algorithm", m_algorithm}, {m_profile + ".ActiveColorFilter", ui->cbObjectType->currentIndex()}});
    vars.scheduleSave();
    RequestValue();
}

void FilterWindow::SetImage(cv::Mat image)
{
    m_capturing = false;
    m_sampling = false;
    m_sampleUnclear = false;
    ++m_sampleTicket;
    m_image = std::move(image);
    m_source->setFrame(m_image.empty() ? QPixmap() : ImageTool::cvMatToQPixmap(m_image));
    m_mask->setFrame({});
    m_status->setText(m_image.empty() ? tr("Capture an image from the detector.")
                                     : tr("Drag a box around one object on Source."));
    updatePreview();
}

void FilterWindow::BeginCapture()
{
    SetImage({});
    m_capturing = true;
    m_status->setText(tr("Capturing image…"));
    refreshControls();
}

void FilterWindow::CaptureFailed(const QString& reason)
{
    m_capturing = false;
    m_status->setText(reason);
    refreshControls();
}

void FilterWindow::SetAvailable(bool available)
{
    m_available = available;
    if (!available)
        m_status->setText(tr("Detector changed or the cell is busy. Close and reopen Filter."));
    refreshControls();
}

void FilterWindow::updatePreview()
{
    for (int i = 0; i < int(m_sliders.size()); ++i)
        m_values[i]->setNum(m_sliders[i]->value());
    ui->lbThreshold->setNum(ui->hsThreshold->value());
    ui->lbBlurSize->setNum(blurSize());
    const auto size = sizeFilter();
    if (size.isValid()) {
        m_sizeSummary->setText(tr("%1 × %2 px").arg(qRound(size.sides.width())).arg(qRound(size.sides.height())));
        if (sizeNeedsSample())
            m_status->setText(tr("Image size changed. Box the object again or turn off Match size."));
    } else {
        m_sizeSummary->clear();
    }
    m_hasMask = false;
    const auto ticket = ++m_previewTicket;
    refreshControls();
    if (!m_image.empty())
        emit requestPreview(ticket, m_image, parameters(), ui->cbInvert->isChecked(), blurSize(), size);
}

void FilterWindow::refreshControls()
{
    const bool editable = m_available && !m_capturing && !m_sampling && !m_image.empty();
    m_source->setSamplingEnabled(editable);
    m_capture->setEnabled(m_available && !m_capturing && !m_sampling);
    ui->controlsFrame->setEnabled(editable);
    m_matchSize->setEnabled(editable);
    m_sizeTolerance->setEnabled(m_matchSize->isChecked());
    m_apply->setEnabled(editable && m_hasMask && !m_sampleUnclear && !sizeNeedsSample());
}

void FilterWindow::sampleColor(QRect box)
{
    if (!m_available || m_capturing || m_sampling || m_image.empty())
        return;
    m_sampling = true;
    m_status->setText(tr("Sampling object…"));
    refreshControls();
    emit requestSample(++m_sampleTicket, m_image, box, blurSize());
}
