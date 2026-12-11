#include "UpdateNotice.h"
#include "UiTheme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QToolButton>

UpdateNotice::UpdateNotice(QWidget* parent)
    : QFrame(parent), m_text(new QLabel(this)), m_install(new QPushButton(tr("Install and restart"), this)),
      m_dismiss(new QToolButton(this))
{
    setObjectName(QStringLiteral("updateNotice"));
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 4, 0);
    layout->setSpacing(6);
    m_text->setObjectName(QStringLiteral("updateNoticeText"));
    UiTheme::setStatusRole(m_text, QStringLiteral("success"));
    m_install->setObjectName(QStringLiteral("updateNoticeInstall"));
    m_install->setToolTip(tr("Close Delta X, install the verified update and open it again. "
                             "Stop automation and disconnect the control devices first."));
    UiTheme::setControlRole(m_install, QStringLiteral("primary"));
    m_dismiss->setObjectName(QStringLiteral("updateNoticeDismiss"));
    m_dismiss->setText(QStringLiteral("×"));
    m_dismiss->setAutoRaise(true);
    m_dismiss->setToolTip(tr("Hide this notice. The update remains available in Help."));
    m_dismiss->setAccessibleName(tr("Hide update notice"));
    layout->addWidget(m_text);
    layout->addWidget(m_install);
    layout->addWidget(m_dismiss);
    connect(m_install, &QPushButton::clicked, this, &UpdateNotice::installRequested);
    connect(m_dismiss, &QToolButton::clicked, this, &QWidget::hide);
    hide();
}

void UpdateNotice::showDownload(const QString& version, int percent)
{
    m_install->hide();
    m_dismiss->hide();
    m_text->setText(tr("Downloading Delta X %1 · %2%").arg(version).arg(percent));
    if (percent == 0) UiTheme::setStatusRole(m_text, QStringLiteral("muted"));
    show();
}

void UpdateNotice::setInstallAvailable(bool available)
{
    m_install->setEnabled(available);
    m_text->setText(available ? tr("Delta X %1 ready").arg(m_version)
                              : tr("Stop automation and disconnect devices to install."));
}

void UpdateNotice::showReady(const QString& version, bool canInstall)
{
    m_version = version;
    UiTheme::setStatusRole(m_text, QStringLiteral("success"));
    setInstallAvailable(canInstall);
    m_install->show();
    m_dismiss->show();
    show();
}

QMessageBox* UpdateNotice::createCloseQuestion(QWidget* parent, const QString& version, bool canInstall)
{
    auto* box = new QMessageBox(QMessageBox::Question, tr("Close software"),
                                tr("Do you want to close the software?"), QMessageBox::NoButton, parent);
    box->setObjectName(QStringLiteral("updateCloseQuestion"));
    box->setTextFormat(Qt::PlainText);
    if (canInstall) {
        box->setInformativeText(tr("Delta X %1 is downloaded and verified. Install it now? "
                                   "Delta X opens again when the update is installed.").arg(version));
        auto* install = box->addButton(tr("Install and restart"), QMessageBox::AcceptRole);
        install->setObjectName(QStringLiteral("updateCloseInstall"));
        box->setDefaultButton(install);
    } else {
        box->setInformativeText(tr("Delta X %1 is downloaded and verified. To install it, stop automation, "
                                   "disconnect the control devices and choose Install and restart.").arg(version));
    }
    auto* close = box->addButton(tr("Close"), QMessageBox::DestructiveRole);
    close->setObjectName(QStringLiteral("updateCloseOnly"));
    box->addButton(QMessageBox::Cancel);
    box->setEscapeButton(QMessageBox::Cancel);
    if (!canInstall)
        box->setDefaultButton(QMessageBox::Cancel);
    // The themed padding is wider than QMessageBox expects, which clipped
    // "Install and restart"; size each button for its text.
    for (auto* button : box->buttons())
        button->setMinimumWidth(button->fontMetrics().horizontalAdvance(button->text()) + 40);
    return box;
}

QPushButton* UpdateNotice::installButton(QMessageBox* question)
{
    return question ? question->findChild<QPushButton*>(QStringLiteral("updateCloseInstall")) : nullptr;
}
