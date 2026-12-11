#include "TwoPointCalibrationDialog.h"

#include "HomographyImageView.h"
#include "UiTheme.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineF>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSignalBlocker>
#include <QToolButton>
#include <cmath>
#include <limits>

TwoPointCalibrationDialog::TwoPointCalibrationDialog(const QString& source, bool flipImageY,
                                                       QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("2-Point Camera Calibration"));
    setMinimumSize(570, 455);
    resize(860, 650);
    auto* layout = new QVBoxLayout(this);
    auto* tools = new QHBoxLayout;
    m_capture = new QPushButton(tr("Capture image"), this);
    m_capture->setObjectName("twoPointCapture");
    auto* fit = new QPushButton(tr("Fit"), this);
    m_clear = new QPushButton(tr("Clear points"), this);
    tools->addWidget(m_capture);
    tools->addWidget(fit);
    tools->addWidget(m_clear);
    tools->addStretch();
    auto* sourceLabel = new QLabel(source, this);
    sourceLabel->setTextFormat(Qt::PlainText);
    tools->addWidget(sourceLabel);
    layout->addLayout(tools);

    m_image = new HomographyImageView(this);
    m_image->setObjectName("twoPointImage");
    m_image->setReferenceOutlineVisible(true);
    layout->addWidget(m_image, 1);
    for (int i = 0; i < 2; ++i) {
        auto* card = new QFrame(m_image->viewport());
        card->setObjectName(QStringLiteral("twoPointCoordinates%1").arg(i + 1));
        card->setProperty("calibrationOverlay", true);
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(8, 5, 8, 5);
        row->setSpacing(5);
        m_labels[i] = new QLabel(QString::number(i + 1), card);
        auto font = m_labels[i]->font();
        font.setBold(true);
        m_labels[i]->setFont(font);
        row->addWidget(m_labels[i]);
        for (const bool isX : {true, false}) {
            const auto axis = isX ? tr("X") : tr("Y");
            auto*& field = isX ? m_x[i] : m_y[i];
            field = new QLineEdit(card);
            field->setObjectName(QStringLiteral("twoPoint%1%2").arg(i + 1)
                .arg(isX ? QStringLiteral("X") : QStringLiteral("Y")));
            field->setAccessibleName(tr("Point %1 · Robot %2 in millimeters").arg(i + 1).arg(axis));
            field->setPlaceholderText(axis);
            field->setFixedWidth(75);
            row->addWidget(field);
            connect(field, &QLineEdit::textChanged, this, &TwoPointCalibrationDialog::updateDraft);
        }
        row->addWidget(new QLabel(tr("mm"), card));
        connect(m_x[i], &QLineEdit::returnPressed, this, [this, i] {
            m_y[i]->setFocus(Qt::TabFocusReason);
            m_y[i]->selectAll();
        });
        connect(m_y[i], &QLineEdit::returnPressed, this, [this, i] {
            if (coordinates(i))
                m_image->setFocus(Qt::TabFocusReason);
        });
        m_editors[i] = card;
        card->hide();
    }

    auto* options = new QHBoxLayout;
    m_flip = new QCheckBox(tr("Flip image Y"), this);
    m_flip->setObjectName("twoPointFlipImageY");
    m_flip->setChecked(flipImageY);
    m_flip->setToolTip(tr("The two points alone cannot tell whether the axes are mirrored. "
                          "Use Verify point on a third mark and change this if the result is mirrored."));
    m_verify = new QToolButton(this);
    m_verify->setText(tr("Verify point"));
    m_verify->setCheckable(true);
    m_verify->setObjectName("twoPointVerify");
    m_verify->setToolTip(tr("Read the draft robot XY at another point without applying the calibration."));
    options->addWidget(m_flip);
    options->addStretch();
    options->addWidget(m_verify);
    layout->addLayout(options);

    m_status = new QLabel(this);
    m_status->setObjectName("twoPointStatus");
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_apply = buttons->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
    m_apply->setObjectName("twoPointApply");
    UiTheme::setControlRole(m_apply, QStringLiteral("primary"));
    layout->addWidget(buttons);
    for (auto* button : findChildren<QPushButton*>())
        button->setAutoDefault(false);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_apply, &QPushButton::clicked, this, [this] {
        if (m_available && !m_waiting && m_solution.isValid)
            accept();
    });
    connect(m_capture, &QPushButton::clicked, this, &TwoPointCalibrationDialog::captureRequested);
    connect(fit, &QPushButton::clicked, m_image, &HomographyImageView::fitFrame);
    connect(m_clear, &QPushButton::clicked, this, &TwoPointCalibrationDialog::clearDraft);
    connect(m_flip, &QCheckBox::toggled, this, &TwoPointCalibrationDialog::updateDraft);
    connect(m_image, &HomographyImageView::viewGeometryChanged, this,
            &TwoPointCalibrationDialog::positionEditors);
    connect(m_image, &HomographyImageView::referenceSelected, this, [this](int i) { m_selected = i; });
    connect(m_image, &HomographyImageView::referencePicked, this, [this](int i, const QPointF&) {
        if (i < 0 || i >= int(m_editors.size()))
            return;
        const bool firstPlacement = m_editors[i]->isHidden();
        if (!m_image->reference(1 - i)) {
            m_selected = 1 - i;
            m_image->selectReference(m_selected);
        }
        updateDraft();
        if (firstPlacement) {
            m_x[i]->setFocus(Qt::MouseFocusReason);
            m_x[i]->selectAll();
        }
    });
    connect(m_verify, &QToolButton::toggled, this, [this](bool enabled) {
        m_image->setVerificationMode(enabled);
        positionEditors();
        m_status->setText(enabled ? tr("Click an independent point and compare its robot XY.")
                                  : tr("Ready to verify or apply."));
    });
    connect(m_image, &HomographyImageView::verificationPicked, this,
            &TwoPointCalibrationDialog::showVerification);
    updateDraft();
}

void TwoPointCalibrationDialog::beginCapture()
{
    m_waiting = true;
    updateDraft();
}

void TwoPointCalibrationDialog::setCaptureError(const QString& reason)
{
    m_waiting = false;
    updateDraft();
    m_status->setText(reason);
}

void TwoPointCalibrationDialog::setCaptureAvailable(bool available)
{
    m_available = available;
    updateDraft();
}

void TwoPointCalibrationDialog::setFrame(const QPixmap& frame)
{
    m_waiting = false;
    m_image->setFrame(frame);
    clearDraft();
}

QSize TwoPointCalibrationDialog::frameSize() const { return m_image->frameSize(); }
bool TwoPointCalibrationDialog::flipImageY() const { return m_flip->isChecked(); }

void TwoPointCalibrationDialog::clearDraft()
{
    m_image->clearReferences();
    m_selected = 0;
    for (int i = 0; i < 2; ++i) {
        const QSignalBlocker x(m_x[i]), y(m_y[i]);
        m_x[i]->clear();
        m_y[i]->clear();
    }
    updateDraft();
}

std::optional<QPointF> TwoPointCalibrationDialog::coordinates(int index) const
{
    auto number = [](const QLineEdit* field, bool& ok) {
        QLocale locale = field->locale();
        locale.setNumberOptions(locale.numberOptions() | QLocale::RejectGroupSeparator);
        const auto text = field->text().trimmed();
        const double localized = locale.toDouble(text, &ok);
        return ok ? localized : text.toDouble(&ok);
    };
    bool validX = false, validY = false;
    const double x = number(m_x[index], validX);
    const double y = number(m_y[index], validY);
    if (!validX || !validY || !std::isfinite(x) || !std::isfinite(y) ||
        std::abs(x) >= 1.e6 || std::abs(y) >= 1.e6)
        return {};
    return QPointF(x, y);
}

void TwoPointCalibrationDialog::updateDraft()
{
    if (m_verify->isChecked()) {
        const QSignalBlocker verify(m_verify);
        m_verify->setChecked(false);
        m_image->setVerificationMode(false);
    }
    m_solution = {};
    const bool editable = m_available && !m_waiting && m_image->hasFrame();
    const auto p1 = m_image->reference(0), p2 = m_image->reference(1);
    const auto xy1 = coordinates(0), xy2 = coordinates(1);
    const bool span = p1 && p2 && QLineF(*p1, *p2).length() >= 8.;
    if (editable && span && xy1 && xy2)
        m_solution = CalibrationMath::calculateImageSimilarity(*p1, *p2, *xy1, *xy2, flipImageY());

    m_capture->setEnabled(m_available && !m_waiting);
    m_clear->setEnabled(editable && (p1 || p2));
    m_image->setPickingEnabled(editable);
    m_flip->setEnabled(editable);
    for (auto* editor : m_editors)
        editor->setEnabled(editable);
    m_verify->setEnabled(m_solution.isValid);
    m_apply->setEnabled(m_solution.isValid);
    positionEditors();

    if (!m_available)
        m_status->setText(tr("Camera input changed or the cell is busy. Close and reopen calibration."));
    else if (m_waiting)
        m_status->setText(tr("Capturing image…"));
    else if (!m_image->hasFrame())
        m_status->setText(tr("Capture the selected detector image."));
    else if (!p1 || !p2)
        m_status->setText(tr("Click point %1 on the image, then enter its robot XY.").arg(m_selected + 1));
    else if (!span)
        m_status->setText(tr("Move the two image points farther apart."));
    else if (!xy1 || !xy2)
        m_status->setText(tr("Enter both robot coordinates in millimeters for each point."));
    else if (!m_solution.isValid)
        m_status->setText(tr("Use two different robot positions and check the coordinates."));
    else
        m_status->setText(tr("Ready. Verify against a third mark before using tracking."));
}

void TwoPointCalibrationDialog::positionEditors()
{
    const QRect visible = m_image->viewport()->rect().adjusted(3, 3, -3, -3);
    if (visible.isEmpty())
        return;
    QRect placed;
    std::array<QPoint, 2> markers{};
    std::array<bool, 2> visibleMarkers{};
    for (int i = 0; i < 2; ++i) {
        if (const auto p = m_image->reference(i)) {
            markers[i] = m_image->mapFromScene(*p);
            visibleMarkers[i] = visible.contains(markers[i]);
        }
    }
    for (int i = 0; i < 2; ++i) {
        auto* card = m_editors[i];
        if (!card)
            continue;
        card->setVisible(visibleMarkers[i] && !m_verify->isChecked());
        if (card->isHidden())
            continue;
        card->adjustSize();
        const QSize size = card->size();
        if (size.width() > visible.width() || size.height() > visible.height()) {
            card->hide();
            continue;
        }
        const auto p = markers[i];
        int bestScore = std::numeric_limits<int>::max();
        QRect best;
        for (const QPoint& corner : {p + QPoint(14, 12), p + QPoint(-size.width() - 14, 12),
                                     p - QPoint(size.width() + 14, size.height() + 12),
                                     p + QPoint(15, -size.height() - 33)}) {
            const QPoint clamped(qBound(visible.left(), corner.x(), visible.right() - size.width() + 1),
                                 qBound(visible.top(), corner.y(), visible.bottom() - size.height() + 1));
            const QRect candidate(clamped, size);
            const auto overlap = placed.isEmpty() ? QRect() : candidate.intersected(placed.adjusted(-4, -4, 4, 4));
            int score = 10 * overlap.width() * overlap.height() + (corner - clamped).manhattanLength();
            for (int j = 0; j < 2; ++j) {
                if (!visibleMarkers[j])
                    continue;
                const auto occupied = candidate.intersected(QRect(markers[j] - QPoint(8, 28), QSize(40, 38)));
                score += 5 * occupied.width() * occupied.height();
            }
            if (score < bestScore) {
                bestScore = score;
                best = candidate;
            }
        }
        card->move(best.topLeft());
        placed = best;
    }
}

void TwoPointCalibrationDialog::showVerification(const QPointF& pixel)
{
    if (!m_solution.isValid)
        return;
    const auto point = m_solution.transform.map(pixel);
    m_status->setText(tr("Robot X %L1 mm · Y %L2 mm")
                      .arg(point.x(), 0, 'f', 2).arg(point.y(), 0, 'f', 2));
}
