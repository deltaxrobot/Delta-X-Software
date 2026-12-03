#include "RobotWindow.h"
#include "TrackingManager.h"

#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <cmath>
#include <functional>

namespace {
class EncoderPickDialog : public QDialog
{
public:
    using QDialog::QDialog;
    std::function<void()> requestStop;

    void reject() override
    {
        if (requestStop) {
            const auto stop = requestStop;
            stop();
        } else {
            QDialog::reject();
        }
    }
};
}

void RobotWindow::openEncoderPickProbe()
{
    const int id = detectorTrackingTarget();
    if (!m_detectorTracking || !TrackingManagerInstance ||
        id < 0 || id >= TrackingManagerInstance->Trackings.size()) {
        QMessageBox::information(this, tr("Encoder Pick Check"),
            tr("In Vision, select the encoder-backed tracking list under Output and start tracking first."));
        return;
    }
    const QPointer<Tracking> tracking = TrackingManagerInstance->Trackings.at(id);
    const auto type = tracking->GetEncoderSourceType();
    if (type != "X Encoder" && type != "Sub Encoder" && type != "Virtual Encoder") {
        QMessageBox::information(this, tr("Encoder Pick Check"),
            tr("This check requires an encoder, not Camera motion."));
        return;
    }
    const bool simulated = type == "Virtual Encoder";

    QFile csv;
    quint64 session = 0;
    static quint64 nextSession = 0;
    int verified = 0;
    int notVerified = 0;
    bool writeFailed = false;
    QByteArray prefix;
    EncoderPickDialog dialog(this);
    dialog.setWindowTitle(tr("Encoder Pick Check"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* description = new QLabel(
        tr("Plan only · One part at a time. No robot, vacuum or conveyor commands."), &dialog);
    description->setWordWrap(true);
    layout->addWidget(description);

    auto* form = new QFormLayout;
    auto* source = new QLabel(tr("Tracking %1 · %2%3").arg(id).arg(tracking->GetEncoderName(),
                                   simulated ? tr(" (simulated)") : QString()), &dialog);
    auto* lead = new QSpinBox(&dialog);
    lead->setRange(20, 2000);
    lead->setValue(200);
    lead->setSuffix(tr(" ms"));
    lead->setToolTip(tr("Time from the prediction to the hypothetical tool contact."));
    auto* gap = new QSpinBox(&dialog);
    gap->setRange(25, 500);
    gap->setValue(150);
    gap->setSuffix(tr(" ms"));
    gap->setToolTip(tr("Reject interpolation between encoder readings farther apart than this."));
    form->addRow(tr("Source"), source);
    form->addRow(tr("Contact lead"), lead);
    form->addRow(tr("Max. encoder gap"), gap);
    layout->addLayout(form);

    auto* status = new QLabel(tr("Choose a new CSV file to start recording."), &dialog);
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(status);
    auto* counter = new QLabel(&dialog);
    layout->addWidget(counter);
    auto* buttons = new QHBoxLayout;
    auto* start = new QPushButton(tr("Record CSV…"), &dialog);
    auto* stop = new QPushButton(tr("Stop recording"), &dialog);
    auto* close = new QPushButton(tr("Close"), &dialog);
    stop->setEnabled(false);
    buttons->addWidget(start);
    buttons->addWidget(stop);
    buttons->addStretch();
    buttons->addWidget(close);
    layout->addLayout(buttons);
    dialog.setMinimumWidth(460);

    const auto updateCount = [&] {
        counter->setText(tr("Compared: %1   ·   Not compared: %2").arg(verified).arg(notVerified));
    };
    const auto requestStop = [&] {
        if (!session || !tracking)
            return;
        stop->setEnabled(false);
        const auto endingSession = session;
        QMetaObject::invokeMethod(tracking.data(), [tracking, endingSession] {
            if (tracking)
                tracking->StopEncoderPickProbe(endingSession);
        }, Qt::QueuedConnection);
    };
    connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(stop, &QPushButton::clicked, &dialog, requestStop);
    connect(start, &QPushButton::clicked, &dialog, [&] {
        if (!tracking || !m_detectorTracking || detectorTrackingTarget() != id) {
            status->setText(tr("Tracking stopped. Close this check and start tracking again."));
            return;
        }
        const QString suggested = QStringLiteral("encoder-pick-%1.csv")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")));
        QString path = QFileDialog::getSaveFileName(&dialog, tr("Record encoder pick check"),
            QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(suggested),
            tr("CSV files (*.csv)"), nullptr, QFileDialog::DontConfirmOverwrite);
        if (path.isEmpty())
            return;
        if (!path.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive))
            path += QStringLiteral(".csv");
        csv.setFileName(path);
        const QByteArray header = ("started_utc,tracking_id,source," + EncoderPickProbe::csvHeader()
                                  + QLatin1Char('\n')).toUtf8();
        if (!csv.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
            csv.write(header) != header.size() || !csv.flush()) {
            status->setText(tr("Could not create a new CSV: %1").arg(csv.errorString()));
            csv.close();
            return;
        }
        prefix = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toUtf8() + ','
            + QByteArray::number(id) + ',' + (simulated ? "virtual," : "physical,");
        verified = notVerified = 0;
        writeFailed = false;
        updateCount();
        status->setText(tr("Recording… waiting for one mapped part and encoder readings."));
        start->setEnabled(false);
        close->setEnabled(false);
        stop->setEnabled(true);
        lead->setEnabled(false);
        gap->setEnabled(false);
        dialog.requestStop = requestStop;
        const auto newSession = session = ++nextSession;
        const int leadMs = lead->value();
        const int maxGapMs = gap->value();
        QMetaObject::invokeMethod(tracking.data(), [tracking, newSession, leadMs, maxGapMs] {
            if (tracking)
                tracking->StartEncoderPickProbe(newSession, leadMs, maxGapMs);
        }, Qt::QueuedConnection);
    });
    connect(tracking.data(), &Tracking::EncoderPickProbeRow, &dialog,
        [&](quint64 rowSession, const QString& fields, const QString& result, double errorMm) {
            if (session != rowSession || writeFailed)
                return;
            const QByteArray line = prefix + fields.toUtf8() + '\n';
            if (csv.write(line) != line.size() || !csv.flush()) {
                writeFailed = true;
                status->setText(tr("CSV write failed: %1").arg(csv.errorString()));
                requestStop();
                return;
            }
            if (std::isfinite(errorMm)) {
                ++verified;
                status->setText(tr("Latest encoder comparison: %1 mm XY error.").arg(errorMm, 0, 'f', 3));
            } else {
                ++notVerified;
                status->setText(tr("Not compared: %1").arg(result));
            }
            updateCount();
        });
    connect(tracking.data(), &Tracking::EncoderPickProbeFinished, &dialog,
        [&](quint64 endedSession, const QString& reason) {
            if (session != endedSession)
                return;
            csv.close();
            session = 0;
            dialog.requestStop = {};
            if (!writeFailed) {
                status->setText(tr("Recording ended (%1). CSV: %2")
                                    .arg(reason, QDir::toNativeSeparators(csv.fileName())));
            }
            start->setEnabled(false); // Reopen the check to pin the source of a new recording.
            close->setEnabled(true);
            close->setFocus();
            stop->setEnabled(false);
        });
    updateCount();
    dialog.exec();
    if (session)
        requestStop();
}
