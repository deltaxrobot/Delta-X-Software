#include "XYCalibrationEditor.h"

#include "CalibrationMath.h"
#include "CellCalibration.h"
#include "DeviceReplies.h"
#include "HomographyImageView.h"
#include "UiTheme.h"
#include "VariableManager.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <opencv2/core.hpp>
#include <utility>

Q_DECLARE_METATYPE(cv::Mat)

namespace
{
QString matrixText(const QTransform& t)
{
    return QStringLiteral("%1   %2   %3\n%4   %5   %6\n%7   %8   %9")
        .arg(t.m11(), 0, 'g', 8)
        .arg(t.m21(), 0, 'g', 8)
        .arg(t.m31(), 0, 'g', 8)
        .arg(t.m12(), 0, 'g', 8)
        .arg(t.m22(), 0, 'g', 8)
        .arg(t.m32(), 0, 'g', 8)
        .arg(t.m13(), 0, 'g', 8)
        .arg(t.m23(), 0, 'g', 8)
        .arg(t.m33(), 0, 'g', 8);
}

std::optional<QPointF> readRobotXY(const QLineEdit* x, const QLineEdit* y)
{
    const auto number = [](const QLineEdit* field, bool& ok)
    {
        const auto text = field->text().trimmed();
        const double standard = text.toDouble(&ok);
        if (ok)
            return standard;
        auto locale = field->locale();
        locale.setNumberOptions(locale.numberOptions() | QLocale::RejectGroupSeparator);
        return locale.toDouble(text, &ok);
    };
    bool okX = false, okY = false;
    const double robotX = number(x, okX), robotY = number(y, okY);
    const QPointF point(robotX, robotY);
    return okX && okY && GeometryCheck::finitePoint(point) ? std::optional<QPointF>(point)
                                                           : std::nullopt;
}
} // namespace

XYCalibrationEditor::XYCalibrationEditor(QWidget* pane, QComboBox* method, Host host)
    : QObject(pane), m_host(std::move(host))
{
    m_method = method;
    m_targetKey = m_host.sourceKey();
    m_targetEpoch = m_host.inputEpoch();
    const auto& vars = VariableManager::instance();
    const auto kind = vars.getVarScoped(m_host.project(), m_targetKey + ".MappingKind").toString();
    const auto stored = vars.getVarScoped(
        m_host.project(), m_targetKey + (kind == "projective" ? ".ProjectiveMapping" : ".Mapping"));
    if (stored.canConvert<QTransform>())
        m_savedMatrix = matrixText(stored.value<QTransform>());
    if (kind == "similarity" || kind == "projective")
        m_savedInputs = vars.getVarScoped(m_host.project(), m_targetKey + ".MappingInputs").toMap();
    for (int i = 0; i < 4; ++i)
    {
        m_x[i] = new QLineEdit(pane);
        m_y[i] = new QLineEdit(pane);
    }
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(0, 0, 0, 0);
    m_source = new QLabel(pane);
    m_source->setTextFormat(Qt::PlainText);
    m_source->setWordWrap(true);
    layout->addWidget(m_source);

    auto* splitter = new QSplitter(Qt::Horizontal, pane);
    splitter->setChildrenCollapsible(false);
    auto* preview = new QWidget(splitter);
    auto* previewLayout = new QVBoxLayout(preview);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    auto* toolbar = new QHBoxLayout;
    m_capture = new QPushButton(tr("Capture image"), preview);
    m_capture->setObjectName("homographyCaptureImage");
    m_capture->setToolTip(tr("Freeze an image without updating detection or tracking."));
    auto* fit = new QToolButton(preview);
    fit->setText(tr("Fit"));
    m_clear = new QToolButton(preview);
    m_clear->setText(tr("Clear points"));
    m_clear->setToolTip(tr("Clear draft points; keep the mapping used by the Detector."));
    toolbar->addWidget(m_capture);
    toolbar->addWidget(fit);
    toolbar->addWidget(m_clear);
    toolbar->addStretch();
    previewLayout->addLayout(toolbar);
    auto* canvas = new QFrame(preview);
    canvas->setFrameShape(QFrame::StyledPanel);
    auto* canvasLayout = new QVBoxLayout(canvas);
    canvasLayout->setContentsMargins(1, 1, 1, 1);
    canvasLayout->setSpacing(0);
    m_status = new QLabel(canvas);
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setObjectName("homographyStatus");
    m_status->setMargin(6);
    canvasLayout->addWidget(m_status);
    m_image = new HomographyImageView(canvas);
    m_image->setObjectName("homographyImage");
    m_image->setMinimumWidth(240);
    m_image->setReferenceOutlineVisible(true);
    m_image->setFrameShape(QFrame::NoFrame);
    canvasLayout->addWidget(m_image, 1);
    previewLayout->addWidget(canvas, 1);

    auto* scroll = new QScrollArea(splitter);
    scroll->setWidgetResizable(true);
    scroll->setMinimumWidth(230);
    auto* inspector = new QWidget;
    scroll->setWidget(inspector);
    auto* options = new QVBoxLayout(inspector);
    options->setContentsMargins(7, 0, 0, 0);
    auto* pairs = new QGridLayout;
    pairs->addWidget(new QLabel(tr("Point"), pane), 0, 0);
    pairs->addWidget(new QLabel(tr("Image px"), pane), 0, 1);
    pairs->addWidget(new QLabel(tr("X mm"), pane), 0, 2);
    pairs->addWidget(new QLabel(tr("Y mm"), pane), 0, 3);
    for (int i = 0; i < 4; ++i)
    {
        auto* point = new QToolButton(pane);
        point->setText(QString::number(i + 1));
        point->setAccessibleName(tr("Reference %1").arg(i + 1));
        point->setObjectName(QStringLiteral("homographyReference%1").arg(i + 1));
        point->setCheckable(true);
        point->setMinimumWidth(28);
        m_rows[i] = point;
        m_pixels[i] = new QLabel(QStringLiteral("—"), pane);
        pairs->addWidget(point, i + 1, 0);
        pairs->addWidget(m_pixels[i], i + 1, 1);
        pairs->addWidget(m_x[i], i + 1, 2);
        pairs->addWidget(m_y[i], i + 1, 3);
        for (auto* field : {m_x[i], m_y[i]})
        {
            field->setMinimumWidth(42);
            field->setMaximumWidth(100);
            field->show();
            connect(field, &QLineEdit::textChanged, this, [this] { solveDraft(); });
        }
        m_x[i]->setAccessibleName(tr("Reference %1 robot X in millimeters").arg(i + 1));
        m_y[i]->setAccessibleName(tr("Reference %1 robot Y in millimeters").arg(i + 1));
        connect(point, &QToolButton::clicked, this, [this, i] { selectReference(i); });
    }
    options->addLayout(pairs);
    m_position = new QLabel(inspector);
    m_position->setWordWrap(true);
    options->addWidget(m_position);
    m_record = new QPushButton(inspector);
    m_record->setObjectName("recordCalibrationXY");
    m_record->setToolTip(
        tr("Read Robot 1 work coordinates into the selected point. Does not move the robot."));
    options->addWidget(m_record);
    m_flip = new QCheckBox(tr("Flip image Y"), inspector);
    m_flip->setChecked(
        similarity() &&
        vars.getVarScoped(m_host.project(), m_targetKey + ".SimilarityFlipY", true).toBool());
    m_flip->setToolTip(tr("Use the independent check to determine the correct handedness."));
    options->addWidget(m_flip);
    m_verify = new QToolButton(inspector);
    m_verify->setText(tr("Check point"));
    m_verify->setObjectName("homographyVerify");
    m_verify->setCheckable(true);
    m_verify->setToolTip(tr("Optional. Pick an independent mark and enter its measured XY. Turn "
                            "off to apply without a check."));
    options->addWidget(m_verify, 0, Qt::AlignLeft);

    auto* check = new QGridLayout;
    m_mapped = new QLabel(inspector);
    m_mapped->setWordWrap(true);
    check->addWidget(m_mapped, 0, 0, 1, 2);
    m_actualX = new QLineEdit(inspector);
    m_actualY = new QLineEdit(inspector);
    for (auto* field : {m_actualX, m_actualY})
        field->setMinimumWidth(62);
    m_actualX->setPlaceholderText(tr("Measured X"));
    m_actualY->setPlaceholderText(tr("Measured Y"));
    m_actualX->setAccessibleName(tr("Independent point measured X (mm)"));
    m_actualY->setAccessibleName(tr("Independent point measured Y (mm)"));
    check->addWidget(m_actualX, 1, 0);
    check->addWidget(m_actualY, 1, 1);
    auto* toleranceLabel = new QLabel(tr("Max. error"), inspector);
    m_tolerance = new QDoubleSpinBox(inspector);
    m_tolerance->setDecimals(2);
    m_tolerance->setRange(0.01, 100.);
    m_tolerance->setValue(1.);
    m_tolerance->setSuffix(tr(" mm"));
    m_tolerance->setKeyboardTracking(false);
    m_tolerance->setAccessibleName(tr("Maximum XY verification error in millimeters"));
    toleranceLabel->setBuddy(m_tolerance);
    check->addWidget(toleranceLabel, 2, 0);
    check->addWidget(m_tolerance, 2, 1);
    m_error = new QLabel(inspector);
    m_error->setWordWrap(true);
    check->addWidget(m_error, 3, 0, 1, 2);
    options->addLayout(check);

    {
        if (!m_savedMatrix.isEmpty())
        {
            auto* saved = new QLabel(m_savedInputs.isEmpty()
                                         ? tr("Previous calibration: matrix only. New points are "
                                              "saved with Apply mapping.")
                                         : tr("Saved calibration for this camera and job."),
                                     inspector);
            saved->setWordWrap(true);
            options->addWidget(saved);
        }
        auto* matrixButton = new QToolButton(inspector);
        matrixButton->setCheckable(true);
        matrixButton->setText(tr("Matrix"));
        options->addWidget(matrixButton, 0, Qt::AlignLeft);
        m_matrix = new QLabel(inspector);
        m_matrix->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_matrix->setWordWrap(true);
        m_matrix->hide();
        options->addWidget(m_matrix);
        connect(matrixButton, &QToolButton::toggled, m_matrix, &QLabel::setVisible);
        matrixButton->setChecked(!m_savedMatrix.isEmpty() && m_savedInputs.isEmpty());
    }
    options->addStretch();
    splitter->addWidget(preview);
    splitter->addWidget(scroll);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 1);
    layout->addWidget(splitter, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, pane);
    m_apply = buttons->addButton(tr("Apply mapping"), QDialogButtonBox::ApplyRole);
    m_apply->setObjectName("detectorXYApplyMapping");
    m_apply->setToolTip(tr("Apply the XY mapping to the selected camera and job."));
    connect(buttons, &QDialogButtonBox::rejected, this, [this] { m_host.close(); });
    layout->addWidget(buttons);
    UiTheme::setControlRole(m_apply, QStringLiteral("primary"));

    connect(fit, &QToolButton::clicked, m_image, &HomographyImageView::fitFrame);
    connect(m_clear, &QToolButton::clicked, this, [this] { resetDraft(); });
    connect(m_capture, &QPushButton::clicked, this, [this] { captureImage(); });
    connect(m_flip, &QCheckBox::toggled, this, [this] { solveDraft(); });
    connect(m_verify, &QToolButton::toggled, this,
            [this](bool checked)
            {
                ++m_editGeneration;
                m_image->setVerificationMode(checked);
                m_rows[m_selected]->setChecked(!checked);
                m_checkPixel.reset();
                m_restoredCheck = false;
                const QSignalBlocker bx(m_actualX), by(m_actualY);
                m_actualX->clear();
                m_actualY->clear();
                refreshCheck();
            });
    const auto checkEdited = [this]
    {
        ++m_editGeneration;
        refreshCheck();
    };
    connect(m_actualX, &QLineEdit::textChanged, this, checkEdited);
    connect(m_actualY, &QLineEdit::textChanged, this, checkEdited);
    connect(m_tolerance, qOverload<double>(&QDoubleSpinBox::valueChanged), this, checkEdited);
    connect(m_image, &HomographyImageView::verificationPicked, this,
            [this](const QPointF& pixel) { showVerification(pixel); });
    connect(m_image, &HomographyImageView::referenceSelected, this,
            [this](int index) { selectReference(index); });
    connect(m_image, &HomographyImageView::referencePicked, this,
            [this](int i, const QPointF& pixel)
            {
                m_pixels[i]->setText(
                    tr("%1, %2").arg(pixel.x(), 0, 'f', 0).arg(pixel.y(), 0, 'f', 0));
                selectReference(i);
                solveDraft();
            });
    connect(m_apply, &QPushButton::clicked, this, [this] { apply(); });
    connect(m_record, &QPushButton::clicked, this,
            [this]
            {
                refresh();
                if (!m_open || !m_record->isEnabled())
                    return;
                m_requestedGeneration = m_editGeneration;
                m_positionRequest = m_host.readPosition();
                refresh();
            });
    connect(method, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int index)
            {
                if (index < 2)
                    resetDraft();
            });
    resetDraft();
    restoreInputs();
}

bool XYCalibrationEditor::similarity() const
{
    return m_method->currentIndex() == 1;
}

bool XYCalibrationEditor::inputAvailable() const
{
    const auto key = m_host.sourceKey();
    return !key.isEmpty() && m_host.inputReady() && m_targetKey == key &&
           m_targetEpoch == m_host.inputEpoch();
}

bool XYCalibrationEditor::frameIsCurrent() const
{
    return m_image->hasFrame() && m_sourceKey == m_host.sourceKey() &&
           m_epoch == m_host.inputEpoch() && m_revision == m_host.pipelineRevision();
}

void XYCalibrationEditor::shutDown()
{
    m_open = false;
    m_waiting = false;
    m_positionRequest = 0;
    restorePreview();
}

bool XYCalibrationEditor::takeResumePreview()
{
    return std::exchange(m_resumePreview, false);
}

void XYCalibrationEditor::clearImage()
{
    m_waiting = false;
    m_ticket = 0;
    m_sourceKey.clear();
    m_image->setFrame({});
    resetDraft();
}

void XYCalibrationEditor::robotSelectionChanged()
{
    ++m_editGeneration;
    refresh();
}

void XYCalibrationEditor::positionReply(const QString& owner, const QString& device,
                                        const QString& reply, quint64 id)
{
    if (!m_open || owner != PositionOwner || device != "robot0" || !id || id != m_positionRequest)
        return;
    m_positionRequest = 0;
    refresh();
    if (m_requestedGeneration != m_editGeneration || !m_record->isEnabled() ||
        !m_record->isVisible() || !DeviceReplies::position(reply))
    {
        m_host.showMessage(tr("XY was not recorded. Select the point and read again."));
        return;
    }
    const bool check = m_verify->isChecked();
    auto* x = check ? m_actualX : m_x[m_selected];
    auto* y = check ? m_actualY : m_y[m_selected];
    const auto axes = reply.split(',');
    const QSignalBlocker bx(x), by(y);
    x->setText(axes[0].trimmed());
    y->setText(axes[1].trimmed());
    if (check)
        refreshCheck();
    else
        solveDraft();
}

void XYCalibrationEditor::imageFailed(quint64 ticket, const QString& reason)
{
    if (!m_waiting || m_ticket != ticket)
        return;
    m_waiting = false;
    restorePreview();
    refresh();
    m_status->setText(reason);
}

void XYCalibrationEditor::imageReady(quint64 ticket, const QPixmap& frame)
{
    if (!m_waiting || m_ticket != ticket)
        return;
    if (!inputAvailable() || m_epoch != m_host.inputEpoch() || m_sourceKey != m_host.sourceKey() ||
        m_captureRevision != m_host.pipelineRevision() || frame.isNull())
    {
        imageFailed(ticket, tr("Detector input changed. Capture a new image."));
        return;
    }
    m_waiting = false;
    m_revision = m_captureRevision;
    const bool first = !m_image->hasFrame();
    const bool sameSize = !first && m_image->frameSize() == frame.size();
    std::array<std::optional<QPointF>, 4> references;
    for (int i = 0; i < referenceCount(); ++i)
        references[i] = m_image->reference(i);
    m_image->setFrame(frame);
    if (sameSize)
    {
        for (int i = 0; i < referenceCount(); ++i)
            if (references[i])
                m_image->setReference(i, *references[i]);
        selectReference(m_selected);
        solveDraft();
    }
    else
    {
        resetDraft();
        if (first && !restoreInputs() && !m_savedInputs.isEmpty())
        {
            m_errorText =
                tr("Saved points do not match this frame or method. Pick new references.");
            refresh();
        }
    }
    restorePreview();
}

void XYCalibrationEditor::restorePreview()
{
    if (std::exchange(m_resumePreview, false) && m_epoch == m_host.inputEpoch() &&
        m_sourceKey == m_host.sourceKey() && inputAvailable())
        m_host.setPreview(true);
}

void XYCalibrationEditor::captureImage()
{
    if (m_waiting || !inputAvailable())
        return;
    m_resumePreview = m_host.previewRunning();
    ++m_editGeneration;
    if (m_resumePreview)
        m_host.setPreview(false);
    m_waiting = true;
    m_sourceKey = m_host.sourceKey();
    m_epoch = m_host.inputEpoch();
    m_captureRevision = m_host.pipelineRevision();
    const auto ticket = m_ticket = m_host.captureImage();
    refresh();
    QTimer::singleShot(CaptureTimeoutMs, this,
                       [this, ticket]
                       {
                           if (!m_waiting || m_ticket != ticket)
                               return;
                           m_waiting = false;
                           restorePreview();
                           refresh();
                           m_status->setText(tr("No image received. Try Capture image again."));
                       });
}

void XYCalibrationEditor::refresh()
{
    const bool editable = m_host.editable();
    const bool targetChanged =
        m_targetKey != m_host.sourceKey() || m_targetEpoch != m_host.inputEpoch();
    const bool available = inputAvailable();
    const bool currentFrame = frameIsCurrent();
    const bool ready = available && currentFrame && !m_waiting;
    const bool robot = m_host.robotSelected();
    const bool check = m_verify->isChecked();
    const QString target = check ? tr("Check") : tr("P%1").arg(m_selected + 1);
    m_record->setText(m_positionRequest ? tr("Reading XY…") : tr("Record XY → %1").arg(target));
    m_record->setEnabled(
        ready && robot && !m_positionRequest &&
        (check ? m_check.mapped.has_value() : m_image->reference(m_selected).has_value()) &&
        m_host.robotIdle());
    const auto& vars = VariableManager::instance();
    m_position->setText(
        robot ? tr("Robot 1 · X %1   Y %2 mm")
                    .arg(vars.getVarScoped(m_host.project(), "robot0.Position.X").toString(),
                         vars.getVarScoped(m_host.project(), "robot0.Position.Y").toString())
              : tr("Robot 1 · Select and connect to record XY"));
    if (!targetChanged)
        m_source->setText(
            tr("%1 · %2 → Robot 1 · Work XY").arg(m_host.cameraName(), m_host.profile()));
    for (int i = 0; i < 4; ++i)
    {
        for (auto* field : QList<QWidget*>{m_rows[i], m_pixels[i], m_x[i], m_y[i]})
        {
            field->setVisible(i < referenceCount());
            field->setEnabled(ready);
        }
    }
    m_flip->setVisible(similarity());
    m_flip->setEnabled(ready);
    m_capture->setEnabled(editable && available && !m_waiting);
    m_clear->setEnabled(ready);
    m_image->setPickingEnabled(ready);
    m_verify->setEnabled(ready && m_solved);
    m_actualX->setEnabled(ready && m_check.mapped.has_value());
    m_actualY->setEnabled(ready && m_check.mapped.has_value());
    const bool checkReady =
        !check ||
        (!m_restoredCheck &&
         GeometryCheck::canApply(m_check, GeometryCheck::Workflow::QuickCalibration, false));
    m_apply->setEnabled(ready && !m_positionRequest && m_solved && !m_applied && checkReady);
    if (targetChanged)
        m_status->setText(tr("Detector input changed. Close and reopen Calibrate XY."));
    else if (!editable)
        m_status->setText(tr("Stop tracking or the running program before changing the mapping."));
    else if (m_waiting)
        m_status->setText(tr("Capturing image…"));
    else if (!available || !currentFrame)
        m_status->setText(available ? tr("Capture an image for this detector input.")
                                    : tr("Connect this camera to edit and verify the mapping."));
    else if (m_applied)
        m_status->setText(tr("Active in this Detector."));
    else if (m_positionRequest)
        m_status->setText(tr("Reading robot XY for %1…").arg(target));
    else if (!m_errorText.isEmpty())
        m_status->setText(m_errorText);
    else if (m_restoredCheck)
        m_status->setText(tr("Saved check shown. Pick a new mark or turn off Check point to apply "
                             "without checking."));
    else if (check && m_apply->isEnabled() && m_check.error)
        m_status->setText(
            tr("Check passed (%1 mm within %2 mm). Click Apply mapping to use this calibration.")
                .arg(*m_check.error, 0, 'f', 3)
                .arg(m_tolerance->value(), 0, 'f', 2));
    else if (m_check.error)
        m_status->setText(
            tr("Error %1 mm exceeds %2 mm. Recheck the mark and measured XY before applying.")
                .arg(*m_check.error, 0, 'f', 3)
                .arg(m_tolerance->value(), 0, 'f', 2));
    else if (check && m_checkPixel && !m_check.mapped)
        m_status->setText(
            tr("Invalid check point. Click a different mark away from the reference points."));
    else if (check && m_check.mapped)
        m_status->setText(
            !robot ? tr("Enter the measured X and Y of this mark, or connect Robot 1 to record XY.")
            : m_record->isEnabled()
                ? tr("Jog Robot 1 to this mark, stop, then click Record XY → Check.")
                : tr("Wait for Robot 1 to be ready and stationary to record XY, or enter measured "
                     "X and Y."));
    else if (check && m_solved)
        m_status->setText(
            tr("References complete. Click a different mark on this image for the check point."));
    else if (m_solved)
        m_status->setText(tr("Ready to apply. Check point is optional."));
    else if (!m_image->reference(m_selected))
        m_status->setText(tr("Click reference %1 on the image.").arg(m_selected + 1));
    else if (!readRobotXY(m_x[m_selected], m_y[m_selected]))
        m_status->setText(
            robot ? tr("Jog to %1, stop, then click Record XY → %1 or enter its measured X and Y.")
                        .arg(target)
                  : tr("Enter the measured X and Y for %1.").arg(target));
    else
    {
        for (int i = 0; i < referenceCount(); ++i)
        {
            if (!m_image->reference(i) || !readRobotXY(m_x[i], m_y[i]))
            {
                m_status->setText(
                    tr("Select P%1 to complete its image point and measured XY.").arg(i + 1));
                break;
            }
        }
    }
}

void XYCalibrationEditor::selectReference(int index)
{
    if (index < 0 || index >= referenceCount())
        return;
    ++m_editGeneration;
    m_verify->setChecked(false);
    m_selected = index;
    for (int i = 0; i < referenceCount(); ++i)
        m_rows[i]->setChecked(i == index);
    m_image->selectReference(index);
    refresh();
}

void XYCalibrationEditor::resetDraft()
{
    m_actualX->clear();
    m_actualY->clear();
    m_image->clearReferences();
    for (int i = 0; i < 4; ++i)
    {
        const QSignalBlocker bx(m_x[i]), by(m_y[i]);
        m_x[i]->clear();
        m_y[i]->clear();
        m_pixels[i]->setText(QStringLiteral("—"));
    }
    selectReference(0);
    solveDraft();
}

bool XYCalibrationEditor::restoreInputs()
{
    const auto& data = m_savedInputs;
    const QSize size(data.value("width").toInt(), data.value("height").toInt());
    const auto rows = data.value("references").toList();
    const int count = referenceCount();
    if (data.value("kind").toString() != (similarity() ? "similarity" : "projective") ||
        size.isEmpty() || (m_image->hasFrame() && m_image->frameSize() != size) ||
        rows.size() != count)
        return false;
    // Validate all rows, including the independent mark, before changing the form.
    auto pairs = rows;
    const bool hasCheck = data.contains("verification");
    if (hasCheck)
        pairs.append(data.value("verification"));
    QVector<QPointF> pixels, measured;
    for (const auto& pair : pairs)
    {
        const auto values = pair.toList();
        if (values.size() != 4)
            return false;
        std::array<double, 4> coordinates;
        for (int i = 0; i < 4; ++i)
        {
            bool ok = false;
            coordinates[i] = values[i].toDouble(&ok);
            if (!ok || !qIsFinite(coordinates[i]))
                return false;
        }
        if (coordinates[0] < 0 || coordinates[0] >= size.width() || coordinates[1] < 0 ||
            coordinates[1] >= size.height())
            return false;
        pixels.append(QPointF(coordinates[0], coordinates[1]));
        measured.append(QPointF(coordinates[2], coordinates[3]));
    }
    bool ok = false;
    const double tolerance = data.value("tolerance").toDouble(&ok);
    if (!ok || !qIsFinite(tolerance) || tolerance < m_tolerance->minimum() ||
        tolerance > m_tolerance->maximum())
        return false;
    const auto fill = [](QLineEdit* x, QLineEdit* y, QPointF value)
    {
        const QSignalBlocker bx(x), by(y);
        x->setText(QString::number(value.x(), 'g', 16));
        y->setText(QString::number(value.y(), 'g', 16));
    };
    for (int i = 0; i < count; ++i)
    {
        m_image->setReference(i, pixels[i]);
        m_pixels[i]->setText(
            tr("%1, %2").arg(pixels[i].x(), 0, 'f', 1).arg(pixels[i].y(), 0, 'f', 1));
        fill(m_x[i], m_y[i], measured[i]);
    }
    m_tolerance->setValue(tolerance);
    solveDraft();
    if (hasCheck)
    {
        m_verify->setChecked(true);
        m_checkPixel = pixels.last();
        m_image->setVerificationPoint(pixels.last());
        fill(m_actualX, m_actualY, measured.last());
        m_restoredCheck = true;
        refreshCheck();
    }
    return true;
}

void XYCalibrationEditor::solveDraft()
{
    ++m_editGeneration;
    m_solved = m_applied = false;
    m_restoredCheck = false;
    m_errorText.clear();
    m_checkPixel.reset();
    m_verify->setChecked(false);
    m_image->setVerificationMode(false);
    if (m_matrix)
        m_matrix->setText(m_savedMatrix.isEmpty() ? QString()
                                                  : tr("Saved matrix:\n%1").arg(m_savedMatrix));
    const int count = referenceCount();
    QVector<QPointF> pixels, robot;
    for (int i = 0; i < count; ++i)
    {
        const auto pixel = m_image->reference(i);
        const auto measured = readRobotXY(m_x[i], m_y[i]);
        if (!pixel || !measured)
            break;
        pixels << *pixel;
        robot << *measured;
    }
    if (pixels.size() == count && m_image->hasFrame())
    {
        if (similarity())
        {
            const auto result = CalibrationMath::calculateImageSimilarity(
                pixels[0], pixels[1], robot[0], robot[1], m_flip->isChecked());
            m_solved = result.isValid;
            m_transform = result.transform;
            m_errorText = result.errorMessage;
        }
        else
        {
            const auto result = CalibrationMath::calculateHomography(pixels, robot);
            m_solved = result.isValid;
            m_transform = result.transform;
            m_errorText = result.errorMessage;
        }
        if (m_solved &&
            CellCalibration::footprint(m_transform, m_image->frameSize(), false).isEmpty())
        {
            m_solved = false;
            m_errorText = tr("This transform is not valid over the captured image.");
        }
        if (m_solved && m_matrix)
        {
            m_matrix->setText(matrixText(m_transform));
        }
    }
    refreshCheck();
}

void XYCalibrationEditor::showVerification(const QPointF& pixel)
{
    if (!m_solved || !m_verify->isChecked())
        return;
    ++m_editGeneration;
    const QSignalBlocker blockX(m_actualX), blockY(m_actualY);
    m_actualX->clear();
    m_actualY->clear();
    m_checkPixel = pixel;
    m_restoredCheck = false;
    refreshCheck();
    if (m_error->text().isEmpty())
        m_actualX->setFocus();
}

void XYCalibrationEditor::refreshCheck()
{
    m_check = {};
    m_mapped->clear();
    m_error->clear();
    if (m_solved && m_checkPixel)
    {
        QVector<QPointF> references;
        for (int i = 0; i < 4; ++i)
            if (auto pixel = m_image->reference(i))
                references << *pixel;
        const auto measured = readRobotXY(m_actualX, m_actualY);
        m_check = GeometryCheck::verify(m_transform, references, *m_checkPixel, measured,
                                        m_tolerance->value());
        if (m_check.mapped)
        {
            m_mapped->setText(tr("Mapped XY: %1, %2 mm")
                                  .arg(m_check.mapped->x(), 0, 'f', 3)
                                  .arg(m_check.mapped->y(), 0, 'f', 3));
            if (m_check.error)
                m_error->setText(tr("XY error: %1 mm · %2")
                                     .arg(*m_check.error, 0, 'f', 3)
                                     .arg(m_check.passes ? tr("within limit") : tr("above limit")));
        }
        else
        {
            m_error->setText(tr("Choose a valid mark away from the reference points."));
        }
    }
    refresh();
}

void XYCalibrationEditor::apply()
{
    refresh();
    if (!m_apply->isEnabled())
        return;
    auto& vars = VariableManager::instance();
    const auto size = m_image->frameSize();
    const bool isSimilarity = similarity();
    const auto method = isSimilarity ? tr("2-point similarity") : tr("4-point planar homography");
    if (!m_host.applyMapping(m_transform, isSimilarity, method, m_flip->isChecked(), size))
    {
        m_status->setText(tr("Mapping not applied. Check the calibration pairs."));
        return;
    }
    const auto prefix = m_host.profile() + ".Calibration.Mapping.";
    QHash<QString, QVariant> values{
        {prefix + "IsValid", true},
        {prefix + "Method", method},
        {prefix + "PointCount", referenceCount()},
        {prefix + "Variable", QString()},
        {prefix + "UpdatedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
    const auto pair = [](QPointF pixel, QPointF measured)
    { return QVariantList{pixel.x(), pixel.y(), measured.x(), measured.y()}; };
    QVariantList references;
    for (int i = 0; i < referenceCount(); ++i)
        references.append(QVariant(pair(*m_image->reference(i), *readRobotXY(m_x[i], m_y[i]))));
    QVariantMap inputs{{"kind", isSimilarity ? "similarity" : "projective"},
                       {"width", size.width()},
                       {"height", size.height()},
                       {"references", references},
                       {"tolerance", m_tolerance->value()}};
    if (m_verify->isChecked())
    {
        inputs.insert("verification", pair(*m_checkPixel, *readRobotXY(m_actualX, m_actualY)));
        values.insert(prefix + "VerificationErrorMm", *m_check.error);
    }
    else
    {
        vars.removeVarScoped(m_host.project(), prefix + "VerificationErrorMm");
    }
    values.insert(m_targetKey + ".MappingInputs", inputs);
    if (isSimilarity)
    {
        values.insert("MappingTransform", QVariant::fromValue(m_transform));
        const auto& t = m_transform;
        values.insert("MappingMatrix", QVariant::fromValue(QMatrix(t.m11(), t.m12(), t.m21(),
                                                                   t.m22(), t.dx(), t.dy())));
    }
    else
    {
        values.insert("PerspectiveTransform", QVariant::fromValue(m_transform));
        const auto& t = m_transform;
        // Built element by element: the Mat_ comma initializer does not compile with OpenCV 5.
        cv::Mat matrix(3, 3, CV_64F);
        const double cells[9] = {t.m11(), t.m21(), t.m31(), t.m12(), t.m22(),
                                 t.m32(), t.m13(), t.m23(), t.m33()};
        for (int i = 0; i < 9; ++i)
            matrix.at<double>(i / 3, i % 3) = cells[i];
        // PerspectiveTransform and the measured pairs are the durable values.
        vars.updateVarScoped(m_host.project(), "PerspectiveMatrix", QVariant::fromValue(matrix),
                             VariableManager::Persistence::Runtime);
    }
    vars.updateBatchScoped(m_host.project(), values);
    vars.scheduleSave();
    m_revision = m_host.pipelineRevision();
    m_applied = true;
    refresh();
    m_host.showMessage(tr("XY mapping applied to this detector and camera."));
    m_host.close();
}
