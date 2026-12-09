#include "GeometryPage.h"

#include "ui_GeometryPage.h"

GeometryPage::GeometryPage(QWidget* tab) : QObject(tab), ui(std::make_unique<Ui::GeometryPage>())
{
    ui->setupUi(tab);
}

GeometryPage::~GeometryPage() = default;
