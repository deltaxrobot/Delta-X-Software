#include "ProjectSocketStatus.h"
#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QToolButton>
#include <QToolTip>
#include "UiTheme.h"

ProjectSocketStatus::ProjectSocketStatus(QWidget* parent) : QWidget(parent)
{
    setObjectName("projectSocketStatus");
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(4, 0, 4, 0);
    row->setSpacing(5);
    phone = new QToolButton(this);
    phone->setObjectName("phoneControlStatus");
    phone->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    phone->setIconSize(QSize(16, 16));
    phone->setFocusPolicy(Qt::StrongFocus);
    connect(phone, &QToolButton::clicked, this, &ProjectSocketStatus::phoneControlRequested);
    label = new QLabel(this);
    label->setObjectName("projectSocketAddress");
    label->setTextFormat(Qt::PlainText);
    copy = new QToolButton(this);
    copy->setObjectName("copyProjectSocketAddress");
    copy->setAccessibleName(tr("Copy socket address"));
    copy->setToolTip(copy->accessibleName());
    copy->setIcon(QIcon(":/icon/Copy_16px.png"));
    copy->setIconSize(QSize(16, 16));
    copy->setProperty("iconOnly", true);
    copy->setAutoRaise(true);
    copy->setFixedSize(26, 24);
    row->addWidget(phone);
    row->addSpacing(6);
    row->addWidget(label);
    row->addWidget(copy);
    connect(copy, &QToolButton::clicked, this, [this] {
        if (endpoint.isEmpty()) return;
        QApplication::clipboard()->setText(endpoint);
        QToolTip::showText(copy->mapToGlobal(QPoint(0, 0)), tr("Socket address copied"), copy);
    });
    setEndpoint({});
    setPhoneControl(false, 0);
}

void ProjectSocketStatus::setEndpoint(const QString& address)
{
    endpoint = address;
    label->setText(endpoint.isEmpty() ? tr("Socket: not listening") : tr("Socket: %1").arg(endpoint));
    label->setToolTip(tr("Socket server for the selected project"));
    copy->setEnabled(!endpoint.isEmpty());
}

void ProjectSocketStatus::setPhoneControl(bool active, int devices, const QStringList& otherProjects)
{
    QString text;
    QString tip;
    if (active) {
        text = devices == 0 ? tr("Phone access on")
             : devices == 1 ? tr("Phone access on · 1 device")
                            : tr("Phone access on · %1 devices").arg(devices);
        tip = devices == 0 ? tr("This project accepts phones on the local network. No device is paired yet.")
                           : tr("Paired devices can move the robots of this project.");
        tip += QLatin1Char('\n') + tr("Click to see the devices or turn phone access off.");
    } else if (!otherProjects.isEmpty()) {
        text = tr("Phone access on in %1").arg(otherProjects.join(QStringLiteral(", ")));
        tip = tr("Phone access is off for this project but on for %1. Select that project to manage it.")
                  .arg(otherProjects.join(QStringLiteral(", ")));
    } else {
        text = tr("Phone control");
        tip = tr("Pair a phone or open Web Control in a browser. Phone access is off.");
    }
    // Restyle first: the on state is bold, and the size must follow that font.
    const bool on = active || !otherProjects.isEmpty();
    phone->setProperty("phoneActive", on);
    UiTheme::setStatusRole(phone, on ? QStringLiteral("success") : QString());
    phone->setText(text);
    phone->setToolTip(tip);
    phone->setAccessibleName(text);
    phone->setAccessibleDescription(tip);
    phone->updateGeometry();
}
