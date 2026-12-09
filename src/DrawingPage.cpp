#include "DrawingPage.h"

#include "DrawingExporter.h"
#include "DrawingWidget.h"
#include "UiTheme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QToolButton>
#include <utility>

namespace
{
QFont pointSize(int size, bool kerning)
{
    QFont font;
    font.setPointSize(size);
    font.setBold(false);
    if (kerning)
        font.setKerning(true);
    return font;
}
} // namespace

DrawingPage::DrawingPage(DrawingExporter* exporter, QTextEdit* editor,
                         std::function<QString()> robotPoint, QWidget* parent)
    : QWidget(parent)
{
    const auto lineEdit = [this](const char* name, const QString& text = {})
    {
        auto* edit = new QLineEdit(text, this);
        edit->setObjectName(QLatin1String(name));
        edit->setMinimumHeight(30);
        return edit;
    };
    const auto comboBox = [this](const char* name, const QStringList& items)
    {
        auto* combo = new QComboBox(this);
        combo->setObjectName(QLatin1String(name));
        combo->setMinimumHeight(30);
        combo->addItems(items);
        return combo;
    };
    const auto label = [this](const char* name, const QString& text = {})
    {
        auto* widget = new QLabel(text, this);
        widget->setObjectName(QLatin1String(name));
        return widget;
    };
    const auto toolButton = [this](const char* name, const QString& text, const char* icon,
                                   bool autoRaise)
    {
        auto* button = new QToolButton(this);
        button->setObjectName(QLatin1String(name));
        button->setText(text);
        button->setIcon(QIcon(QLatin1String(icon)));
        button->setAutoRaise(autoRaise);
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        return button;
    };
    const auto pushButton = [this](const char* name, const QString& text)
    {
        auto* button = new QPushButton(text, this);
        button->setObjectName(QLatin1String(name));
        return button;
    };

    // The same controls, names and defaults that RobotWindow.ui used to hold.
    auto* preview = label("lbImageForDrawing");
    preview->setScaledContents(false);
    auto* pixelWidth = label("lbImageWidth", QStringLiteral("W: 300"));
    pixelWidth->setFont(pointSize(8, true));
    auto* pixelHeight = label("lbImageHeight", QStringLiteral("H: 100"));
    pixelHeight->setFont(pointSize(8, true));
    auto* height = lineEdit("leHeightScale", QStringLiteral("100"));
    auto* width = lineEdit("leWidthScale", QStringLiteral("100"));
    auto* spacing = lineEdit("leSpace", QStringLiteral("1"));
    auto* threshold = lineEdit("leDrawingThreshold", QStringLiteral("150"));
    threshold->setFont(pointSize(8, true));
    auto* slider = new QSlider(Qt::Horizontal, this);
    slider->setObjectName(QStringLiteral("hsDrawingThreshold"));
    slider->setMaximum(255);
    slider->setValue(150);
    auto* inverse = new QCheckBox(this);
    inverse->setObjectName(QStringLiteral("cbReverseDrawing"));
    auto* method = comboBox("cbDrawMethod", {QStringLiteral("Line"), QStringLiteral("Dot")});
    auto* conversion = comboBox("cbConversionTool", {QStringLiteral("Threshold"),
                                                     QStringLiteral("Vectorize"),
                                                     QStringLiteral("Gray")});
    m_canvas = new DrawingWidget(this);
    m_canvas->setObjectName(QStringLiteral("lbDrawingArea"));
    m_canvas->setScaledContents(true);
    auto* effector = comboBox("cbDrawingEffector", {QStringLiteral("Laser"), QStringLiteral("Pen")});
    auto* travelZ = lineEdit("leSafeZHeight");
    auto* travelSpeed = lineEdit("leTravelSpeed");
    auto* drawingSpeed = lineEdit("leDrawingSpeed");
    auto* acceleration = lineEdit("leDrawingAcceleration");
    auto* pointA = lineEdit("leADrawingPoint");
    auto* pointB = lineEdit("leBDrawingPoint");
    auto* pointC = lineEdit("leCDrawingPoint");

    auto* cursor = toolButton("pbCursor", tr("Cursor"), ":/icon/Cursor-color_16px.png", true);
    auto* line = toolButton("pbDrawLine", tr("Line"), ":/icon/Line_16px.png", true);
    auto* rectangle =
        toolButton("pbDrawRectangle", tr("Rectangle"), ":/icon/Rectangular_16px.png", true);
    auto* circle = toolButton("pbDrawCircle", tr("Circle"), ":/icon/Circle_16px.png", true);
    auto* arc = toolButton("pbDrawArc", tr("Arc"), ":/icon/Circled Notch_16px.png", true);
    auto* clear = toolButton("pbEraserAll", tr("Clear All"), ":/icon/Eraser_16px.png", true);
    auto* zoomOut = toolButton("pbZoomOut", tr("Zoom Out"), ":/icon/Zoom Out_16px.png", true);
    auto* zoomIn = toolButton("pbZoomIn", tr("Zoom In"), ":/icon/Zoom In_16px.png", true);
    auto* openImage =
        toolButton("pbOpenPicture", tr("Load Image"), ":/icon/icons8_image_96px.png", false);
    auto* convert =
        toolButton("pbPainting", tr("Draw"), ":/icon/icons8_pencil_drawing_96px.png", false);
    auto* exportGcode =
        toolButton("pbExportDrawingGcodes", tr("Export G-code"), ":/icon/icons8_code_96px.png", false);
    for (auto* button : {openImage, convert, exportGcode})
    {
        button->setFont(pointSize(10, false));
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    }
    openImage->setIconSize(QSize(20, 20));
    convert->setIconSize(QSize(20, 20));
    exportGcode->setIconSize(QSize(64, 64));
    auto* pasteA = pushButton("pbGetPlaneAPoint", QStringLiteral("A"));
    auto* pasteB = pushButton("pbGetPlaneBPoint", QStringLiteral("B"));
    auto* pasteC = pushButton("pbGetPlaneCPoint", QStringLiteral("C"));

    // The form was polished before the exporter laid it out; keep that order.
    UiTheme::polishWidgetTree(this);
    // The form polished this button before SetupPanel gave it the primary
    // role, so the role has never been drawn. Keep that look here.
    exportGcode->ensurePolished();
    exporter->SetDrawingParameterPointer(preview, pixelWidth, pixelHeight, height, width, spacing,
                                         threshold, slider, inverse, method, conversion);
    exporter->SetDrawingAreaWidget(m_canvas);
    exporter->SetGcodeEditor(editor);
    exporter->SetEffector(effector);
    exporter->SetGcodeExportParameterPointer(travelZ, travelSpeed, drawingSpeed, acceleration);
    exporter->SetDrawingPointInPlane(pointA, pointB, pointC);
    exporter->SetupPanel(this);

    connect(openImage, &QToolButton::clicked, exporter, &DrawingExporter::OpenImage);
    connect(convert, &QToolButton::clicked, exporter, &DrawingExporter::ConvertToDrawingArea);
    connect(line, &QToolButton::clicked, m_canvas, &DrawingWidget::SelectLineTool);
    connect(rectangle, &QToolButton::clicked, m_canvas, &DrawingWidget::SelectRectangleTool);
    connect(circle, &QToolButton::clicked, m_canvas, &DrawingWidget::SelectCircleTool);
    connect(arc, &QToolButton::clicked, m_canvas, &DrawingWidget::SelectArcTool);
    connect(zoomIn, &QToolButton::clicked, m_canvas, &DrawingWidget::SelectZoomInTool);
    connect(zoomOut, &QToolButton::clicked, m_canvas, &DrawingWidget::SelectZoomOutTool);
    connect(clear, &QToolButton::clicked, m_canvas, &DrawingWidget::EraserAll);
    connect(cursor, &QToolButton::clicked, m_canvas, &DrawingWidget::SelectCursor);
    connect(exportGcode, &QToolButton::clicked, exporter, &DrawingExporter::ExportGcodes);
    const auto paste = [robotPoint = std::move(robotPoint)](QLineEdit* point)
    { return [robotPoint, point] { point->setText(robotPoint()); }; };
    connect(pasteA, &QPushButton::clicked, this, paste(pointA));
    connect(pasteB, &QPushButton::clicked, this, paste(pointB));
    connect(pasteC, &QPushButton::clicked, this, paste(pointC));
}
