#include "LensCalibrationDialog.h"

#include "UiTheme.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <utility>

LensCalibrationDialog::LensCalibrationDialog(const CameraCalibration::Profile* current,
                                             const cv::Mat& currentFrame, StillValid stillValid,
                                             Apply apply, QWidget* parent)
    : QDialog(parent), m_stillValid(std::move(stillValid)), m_apply(std::move(apply))
{
    setWindowTitle(tr("Camera lens calibration"));
    setMinimumWidth(560);
    auto* root = new QVBoxLayout(this);
    auto* instructions = new QLabel(
        tr("Use a flat chessboard. Columns and rows are INNER corners, not squares. "
           "Capture at least 8 diverse views: center, all corners, different distances and tilts."),
        this);
    instructions->setWordWrap(true);
    root->addWidget(instructions);

    auto* settings = new QFormLayout;
    m_columns = new QSpinBox(this);
    m_columns->setObjectName(QStringLiteral("lensBoardColumns"));
    m_columns->setRange(3, 30);
    m_columns->setValue(9);
    m_rows = new QSpinBox(this);
    m_rows->setObjectName(QStringLiteral("lensBoardRows"));
    m_rows->setRange(3, 30);
    m_rows->setValue(6);
    m_squareSize = new QDoubleSpinBox(this);
    m_squareSize->setObjectName(QStringLiteral("lensSquareSize"));
    m_squareSize->setRange(0.001, 1000.0);
    m_squareSize->setDecimals(3);
    m_squareSize->setValue(25.0);
    m_squareSize->setSuffix(tr(" mm"));
    settings->addRow(tr("Inner corner columns"), m_columns);
    settings->addRow(tr("Inner corner rows"), m_rows);
    settings->addRow(tr("Square size"), m_squareSize);
    root->addLayout(settings);

    m_liveStatus = new QLabel(tr("Waiting for a camera frame..."), this);
    m_liveStatus->setObjectName(QStringLiteral("lensLiveStatus"));
    m_sampleStatus = new QLabel(this);
    m_sampleStatus->setObjectName(QStringLiteral("lensSampleStatus"));
    auto* profileStatus = new QLabel(this);
    if (current)
    {
        profileStatus->setText(tr("Current profile: READY — %1x%2, RMS %3 px, %4 samples")
                                   .arg(current->imageSize.width())
                                   .arg(current->imageSize.height())
                                   .arg(current->rmsErrorPx, 0, 'f', 3)
                                   .arg(current->sampleCount));
        UiTheme::setStatusRole(profileStatus, QStringLiteral("success"));
    }
    else
    {
        profileStatus->setText(tr("Current profile: NOT CALIBRATED"));
        UiTheme::setStatusRole(profileStatus, QStringLiteral("warning"));
    }
    root->addWidget(m_liveStatus);
    root->addWidget(m_sampleStatus);
    root->addWidget(profileStatus);

    auto* actions = new QHBoxLayout;
    auto* captureButton = new QPushButton(tr("Capture sample"), this);
    captureButton->setObjectName(QStringLiteral("lensCapture"));
    m_removeLast = new QPushButton(tr("Remove last"), this);
    m_removeLast->setObjectName(QStringLiteral("lensRemoveLast"));
    m_clear = new QPushButton(tr("Clear samples"), this);
    m_clear->setObjectName(QStringLiteral("lensClear"));
    m_calculate = new QPushButton(tr("Calculate and apply"), this);
    m_calculate->setObjectName(QStringLiteral("lensCalculate"));
    actions->addWidget(captureButton);
    actions->addWidget(m_removeLast);
    actions->addWidget(m_clear);
    actions->addStretch();
    actions->addWidget(m_calculate);
    root->addLayout(actions);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);

    connect(captureButton, &QPushButton::clicked, this, &LensCalibrationDialog::capture);
    connect(m_removeLast, &QPushButton::clicked, this, [this] {
        m_sampler.removeLast();
        refreshSamples();
    });
    connect(m_clear, &QPushButton::clicked, this, [this] {
        m_sampler.clear();
        refreshSamples();
    });
    connect(m_calculate, &QPushButton::clicked, this, &LensCalibrationDialog::calculate);

    if (!currentFrame.empty())
    {
        m_latestFrame = currentFrame.clone();
        m_liveStatus->setText(
            tr("Current frame: %1 x %2").arg(m_latestFrame.cols).arg(m_latestFrame.rows));
    }
    refreshSamples();
}

void LensCalibrationDialog::showFrame(const cv::Mat& frame)
{
    m_latestFrame = frame.clone();
    m_liveStatus->setText(tr("Live frame: %1 x %2").arg(m_latestFrame.cols).arg(m_latestFrame.rows));
    UiTheme::setStatusRole(m_liveStatus, QStringLiteral("info"));
}

void LensCalibrationDialog::capture()
{
    const auto added =
        m_sampler.add(m_latestFrame, QSize(m_columns->value(), m_rows->value()));
    switch (added.outcome)
    {
    case LensCalibrationSampler::Outcome::NoFrame:
        QMessageBox::warning(this, tr("Lens calibration"),
                             tr("No camera frame is available. Start camera capture first."));
        return;
    case LensCalibrationSampler::Outcome::BoardNotFound:
        m_liveStatus->setText(
            tr("Chessboard not found — improve lighting/focus and show the full board"));
        UiTheme::setStatusRole(m_liveStatus, QStringLiteral("danger"));
        return;
    case LensCalibrationSampler::Outcome::TooSimilar:
        m_liveStatus->setText(
            tr("View is too similar to an existing sample — move or tilt the board"));
        UiTheme::setStatusRole(m_liveStatus, QStringLiteral("warning"));
        return;
    case LensCalibrationSampler::Outcome::Accepted:
        m_liveStatus->setText(tr("Chessboard accepted (%1 corners)").arg(added.corners));
        UiTheme::setStatusRole(m_liveStatus, QStringLiteral("success"));
        refreshSamples();
        return;
    }
}

void LensCalibrationDialog::calculate()
{
    if (m_stillValid && !m_stillValid())
    {
        reject();
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const CameraCalibration::Result result = CameraCalibration::calibrate(
        m_sampler.images(), QSize(m_columns->value(), m_rows->value()), m_squareSize->value());
    QApplication::restoreOverrideCursor();
    if (!result.isValid)
    {
        QMessageBox::warning(this, tr("Lens calibration"), result.errorMessage);
        return;
    }
    if (!m_apply || !m_apply(result.profile))
    {
        QMessageBox::critical(this, tr("Lens calibration"),
                              tr("Calibration succeeded but the profile could not be saved."));
        return;
    }
    m_applied = result.profile;
    accept();
}

void LensCalibrationDialog::refreshSamples()
{
    m_sampleStatus->setText(tr("Accepted samples: %1 / %2 minimum")
                                .arg(m_sampler.count())
                                .arg(LensCalibrationSampler::MinimumSamples));
    const bool hasSamples = !m_sampler.isEmpty();
    m_removeLast->setEnabled(hasSamples);
    m_clear->setEnabled(hasSamples);
    m_calculate->setEnabled(m_sampler.isEnough());
    // The board cannot change once views of it are kept.
    m_columns->setEnabled(!hasSamples);
    m_rows->setEnabled(!hasSamples);
    m_squareSize->setEnabled(!hasSamples);
}
