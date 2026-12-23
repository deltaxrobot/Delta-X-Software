#include "VisionPage.h"

#include "Object.h"
#include "VisionWorkflow.h"
#include "ui_VisionPage.h"

VisionPage::VisionPage(QWidget* tab) : QObject(tab), ui(std::make_unique<Ui::VisionPage>())
{
    ui->setupUi(tab);
}

VisionPage::~VisionPage() = default;

void VisionPage::triggerToolbarAction(const VisionWorkflow::State& state)
{
    using VisionWorkflow::Action;
    switch (state.action)
    {
    case Action::SelectSource:
        emit selectSourceRequested();
        break;
    case Action::OpenFile:
        ui->pbLoadTestImage->click();
        break;
    case Action::GoToStep:
        emit setupStepRequested(state.blockedStep, state.blocked);
        break;
    case Action::Start:
    case Action::Stop:
        emit trackingRequested(state.action == Action::Start);
        break;
    case Action::Unavailable:
        break;
    }
}

CircleDetectionParameters VisionPage::circleParameters() const
{
    CircleDetectionParameters parameters;
    const int edgeThreshold = ui->leEdgeThreshold->text().toInt();
    const int centerThreshold = ui->leCenterThreshold->text().toInt();
    const int minRadius = ui->leMinRadius->text().toInt();
    const int maxRadius = ui->leMaxRadius->text().toInt();
    if (edgeThreshold > 0)
        parameters.edgeThreshold = edgeThreshold;
    if (centerThreshold > 0)
        parameters.centerThreshold = centerThreshold;
    if (minRadius > 0)
        parameters.minRadius = minRadius;
    parameters.maxRadius = maxRadius > parameters.minRadius ? maxRadius : parameters.minRadius + 50;
    return parameters;
}

Object VisionPage::objectFilterFromImageRect(const QRectF& rect)
{
    const int length = rect.height();
    const int width = rect.width();
    ui->leWRec->setText(QString::number(width));
    ui->leLRec->setText(QString::number(length));

    Object filter;
    filter.RangeLength.Min.Image = length * ui->leMinLRec->text().toFloat();
    filter.RangeLength.Max.Image = length * ui->leMaxLRec->text().toFloat();
    filter.RangeWidth.Min.Image = width * ui->leMinWRec->text().toFloat();
    filter.RangeWidth.Max.Image = width * ui->leMaxWRec->text().toFloat();
    return filter;
}

void VisionPage::showImageInfo()
{
    const auto size = ui->gvImageViewer->GetImageSize();
    ui->lbMatSize->setText(size.isEmpty() ? QString()
                                          : QStringLiteral("%1 × %2").arg(size.width()).arg(size.height()));
    ui->lbDisplayRatio->setText(QStringLiteral("%1%").arg(qRound(ui->gvImageViewer->GetRatio() * 100)));
}
