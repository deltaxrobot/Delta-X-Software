#include "ImageViewer.h"
#include "CropOverlay.h"

ImageViewer::ImageViewer(QWidget *parent) :
    QGraphicsView(parent)
{
    ViewerScene = new CustomScene();
    setScene(ViewerScene);
    const QColor viewerBackground(QStringLiteral("#1E1E20"));
    ViewerScene->setBackgroundBrush(viewerBackground);
    setBackgroundBrush(viewerBackground);
    setFrameShape(QFrame::NoFrame);
    setFitMode(true);

    ImageItem = new QGraphicsPixmapItem();
    ImageItem->setZValue(-1);

    ViewerScene->addItem(ImageItem);

    cLine.SetScene(scene());
    cRect.SetScene(scene());
    cPoint.SetScene(scene());
    cPoint2.SetScene(scene());
    cQuadangle.SetScene(scene());

    SelectNoTool();

    setMoveHand(true);

    for (int i = 0; i < MAX_DRAWING_OBJECT_NUMBER; i++)
    {
        QGraphicsPolygonItem* polygonItem = new QGraphicsPolygonItem();
        polygonItems.append(polygonItem);
        polygonItem->setVisible(false);
        polygonItem->setPen(QPen(Qt::red, 2));

        QGraphicsTextItem* textItem = new QGraphicsTextItem();
        textItems.append(textItem);
        textItem->setVisible(false);
        textItem->setDefaultTextColor(Qt::red);

        ViewerScene->addItem(polygonItem);
        ViewerScene->addItem(textItem);
    }
    QPen highlightPen(QColor(QStringLiteral("#3fe6ff")), 3);
    highlightPen.setCosmetic(true);
    m_highlightedObject = ViewerScene->addPolygon({}, highlightPen, QBrush(QColor(63, 230, 255, 45)));
    m_highlightedObject->setZValue(4);
    m_highlightedObject->hide();

    LoadSetting(Prefix);
}

ImageViewer::~ImageViewer()
{
    delete m_highlightedObject;
    for(int i = 0; i < rectItems.count(); i++)
    {
        delete rectItems[i];
    }

    rectItems.clear();

    for(int i = 0; i < polygonItems.count(); i++)
    {
        delete polygonItems[i];
    }

    polygonItems.clear();

    for(int i = 0; i < textItems.count(); i++)
    {
        delete textItems[i];
    }

    textItems.clear();
}

void ImageViewer::InitParameter()
{
    if (ImageItem == NULL)
        return;

    imgWidth = ImageItem->pixmap().width();
    imgHeight = ImageItem->pixmap().height();

    int quadangleOffset = imgHeight / 4;
    int areaOffset = 25;

    if (cQuadangle.GetPolygon().count() == 0)
    {
        QPolygonF poly;
        poly.append(QPointF(imgWidth / 2 - quadangleOffset, imgHeight / 2 - quadangleOffset));
        poly.append(QPointF(imgWidth / 2 - quadangleOffset, imgHeight / 2 + quadangleOffset));
        poly.append(QPointF(imgWidth / 2 + quadangleOffset, imgHeight / 2 + quadangleOffset));
        poly.append(QPointF(imgWidth / 2 + quadangleOffset, imgHeight / 2 - quadangleOffset));

        cQuadangle.SetPolygon(poly);

        VariableManager::instance().updateVarScoped(ProjectName, Prefix + "Quadangle", cQuadangle.GetPolygon());

        emit changedQuadrangle(poly);
    }

    if (cArea.GetValue() == QRectF(0, 0, 0, 0))
    {
        cArea.SetTopLeft(QPointF(areaOffset, areaOffset));
        cArea.SetBottomRight(QPointF(imgWidth - areaOffset, imgHeight - areaOffset));

        VariableManager::instance().updateVarScoped(ProjectName, Prefix + "Area", cArea.GetValue());

        emit changedArea(cArea.GetValue());
    }

    if (cRect.GetValue() == QRectF(0, 0, 0, 0))
    {
        cRect.SetValue(QRectF(200, 200, 30, 15));

        VariableManager::instance().updateVarScoped(ProjectName, Prefix + "Rectangle", cRect.GetValue());

        emit changedRect(cRect.GetValue());
    }
}

void ImageViewer::SaveSetting(QSettings *setting)
{
    QPointF p1 = cPoint.GetValue();
    QPointF p2 = cPoint2.GetValue();

    QHash<QString, QVariant> values;
    values.insert(Prefix + "Point1", p1);
    values.insert(Prefix + "Point2", p2);
    values.insert(Prefix + "Quadangle", cQuadangle.GetPolygon());
    values.insert(Prefix + "Area", cArea.GetValue());
    values.insert(Prefix + "Rectangle", cRect.GetValue());
    VariableManager::instance().updateBatchScoped(ProjectName, values);
}

void ImageViewer::LoadSetting(QString prefix = "detect0.")
{
    Prefix = prefix;

    cPoint.SetValue(VariableManager::instance().getVarScoped(ProjectName, prefix + "Point1").toPointF());
    cPoint2.SetValue(VariableManager::instance().getVarScoped(ProjectName, prefix + "Point2").toPointF());

    cQuadangle.SetPolygon(VariableManager::instance().getVarScoped(ProjectName, prefix + "Quadangle").value<QPolygonF>());
    cArea.SetValue(VariableManager::instance().getVarScoped(ProjectName, prefix + "Area").toRectF());
    cRect.SetValue(VariableManager::instance().getVarScoped(ProjectName, prefix + "Rectangle").toRectF());

    emit changedPoints(cPoint.GetValue(), cPoint2.GetValue());
    emit changedQuadrangle(cQuadangle.GetPolygon());
    emit changedArea(cArea.GetValue());
    emit changedRect(cRect.GetValue());
    viewport()->update();
}

// A fitted image is fully visible, so it needs no scroll bars. Keeping them off
// also stops a layout loop: with scroll bars as needed, overlay items outside
// the image can make the fitted scene need scroll bars, which shrink the
// viewport, which refits smaller, which removes them, and so on.
void ImageViewer::setFitMode(bool fit)
{
    m_fitImage = fit;
    const auto policy = fit ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded;
    if (horizontalScrollBarPolicy() != policy)
        setHorizontalScrollBarPolicy(policy);
    if (verticalScrollBarPolicy() != policy)
        setVerticalScrollBarPolicy(policy);
}

void ImageViewer::ZoomIn(qreal value)
{
    setFitMode(false);
    Zoom(qMin<qreal>(12, CurrentZoom * value));
}

void ImageViewer::ZoomOut(qreal value)
{
    setFitMode(false);
    Zoom(qMax<qreal>(0.01, CurrentZoom / value));
}

void ImageViewer::Zoom(qreal value)
{
    if (qFuzzyCompare(value, CurrentZoom))
        return;
    CurrentZoom = value;
    cLine.SetThin(1.0f/value);
    cRect.SetThin(1.0f/value);
    cPoint.SetThin(1.0f/value);
    cPoint2.SetThin(1.0f/value);
    cQuadangle.SetThin(1.0f/value);
    cArea.SetThin(1.0f/value);

    QTransform matrix;
    matrix.scale(value, value);

    setTransform(matrix);
    emit zoomChanged();
}

void ImageViewer::FitImage()
{
    setFitMode(true);
    if (!ImageItem)
        return;
    const QRectF imageBounds = ImageItem->boundingRect();
    const QSize available = viewport()->size() - QSize(12, 12);
    if (imageBounds.isEmpty() || available.isEmpty())
        return;

    Zoom(qMin(available.width() / imageBounds.width(),
              available.height() / imageBounds.height()));
    centerOn(imageBounds.center());
}

void ImageViewer::resizeEvent(QResizeEvent* event)
{
    QGraphicsView::resizeEvent(event);
    if (m_fitImage)
        FitImage();
}

void ImageViewer::SetImage(QPixmap pixmap)
{
    const QSize previousSize = ImageItem->pixmap().size();
    const bool hadImage = !ImageItem->pixmap().isNull();
    ImageItem->setPixmap(pixmap);

    if (isFirstLoad && !pixmap.isNull())
    {
        isFirstLoad = false;
        InitParameter();
    }

    if (pixmap.width() != imgWidth || pixmap.height() != imgHeight)
    {
//        updateScale(float(pixmap.width()) / imgWidth);

        imgWidth = pixmap.width();
        imgHeight = pixmap.height();
    }

    if (pixmap.isNull())
        setFitMode(true);
    else if (m_fitImage && pixmap.size() != previousSize)
        FitImage();
    if (hadImage != !pixmap.isNull())
        emit imageAvailabilityChanged(!pixmap.isNull());
    viewport()->update();
}

void ImageViewer::SetQuadrangle(QPolygonF poly)
{
    if (poly.count() < 4)
        return;

    if (isInRange(poly))
    {
        for (int i = 0; i < 4; i++)
        {
            QPointF p = poly.at(i);
            p.setX(p.x() * imgWidth);
            p.setY(p.y() * imgHeight);
            cQuadangle.SetPoint(p, i);
        }
    }
    else
    {
        for (int i = 0; i < 4; i++)
        {
            cQuadangle.SetPoint(poly.at(i), i);
        }
    }

    VariableManager::instance().updateVarScoped(ProjectName, Prefix + "Quadangle", cQuadangle.GetPolygon());

    SelectQuadrangleTool();
}

void ImageViewer::DrawObjects(QList<QPolygonF> polygons) {
    m_detectionBoxes.clear();
    viewport()->update();
    QList<QPolygonF> pls;
    QMap<QString, QPointF> texts;

    int count = qMin(polygons.size(), MAX_DRAWING_OBJECT_NUMBER);

    for(int i = 0; i < count; ++i) {
        const QPolygonF& poly = polygons[i];
        if (poly.isEmpty())
            continue;
        pls.append(poly);

        // Find the polygon centre.
        QPointF center = PointTool::GetCenterOfPolygon(poly);
        texts.insert(QString::number(i + 1), QPointF(center.x(), center.y()));
    }

    DrawPolygons(pls);
    DrawTexts(texts);
}

void ImageViewer::setDetectionBoxes(const QList<DetectionBoxOverlay>& boxes)
{
    if (visiblePolygon || visibleText) {
        DrawPolygons({});
        DrawTexts({});
    }
    m_detectionBoxes = boxes;
    m_showDetectionBoxes = true;
    viewport()->update();
}

void ImageViewer::paintDetectionBoxes(QPainter& painter) const
{
    const auto transform = viewportTransform();
    const QRectF image = transform.mapRect(ImageItem->sceneBoundingRect())
                             .intersected(viewport()->rect());
    if (image.isEmpty())
        return;
    painter.save();
    painter.resetTransform();
    painter.setClipRect(image, Qt::IntersectClip);
    painter.setRenderHint(QPainter::Antialiasing);
    QFont font = this->font();
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    // Rejected candidates follow accepted detections in the frame. Paint them underneath.
    for (auto it = m_detectionBoxes.crbegin(); it != m_detectionBoxes.crend(); ++it) {
        const auto polygon = transform.map(it->outline);
        const QRectF bounds = polygon.boundingRect().intersected(image);
        if (bounds.isEmpty())
            continue;
        const QColor edge = it->belowThreshold ? QColor(255, 196, 100) : QColor(72, 235, 183);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(edge, 2, it->belowThreshold ? Qt::DashLine : Qt::SolidLine));
        painter.drawPolygon(polygon);

        if (!it->heading.isNull()) {
            const QLineF arrow = transform.map(it->heading);
            const auto unit = arrow.unitVector();
            const auto axis = unit.p2() - unit.p1();
            const QPointF normal(-axis.y(), axis.x());
            const qreal size = qMin<qreal>(8, arrow.length() * 0.4);
            painter.setPen(QPen(edge, 2));
            painter.drawLine(arrow);
            painter.setBrush(edge);
            painter.drawPolygon(QPolygonF{arrow.p2(), arrow.p2() - size * axis + size * 0.5 * normal,
                                           arrow.p2() - size * axis - size * 0.5 * normal});
        }
        if (it->pickPoint) {
            const auto pick = transform.map(*it->pickPoint);
            painter.setPen(QPen(Qt::black, 3));
            painter.drawLine(pick - QPointF(5, 0), pick + QPointF(5, 0));
            painter.drawLine(pick - QPointF(0, 5), pick + QPointF(0, 5));
            painter.setPen(QPen(Qt::white, 1));
            painter.drawLine(pick - QPointF(5, 0), pick + QPointF(5, 0));
            painter.drawLine(pick - QPointF(0, 5), pick + QPointF(0, 5));
        }
        const QString suffix = QStringLiteral("  %1%").arg(it->confidence * 100, 0, 'f', 1)
                               + (!it->rejectionReason.isEmpty() ? QStringLiteral(" · ") + it->rejectionReason :
                                  (it->belowThreshold ? tr(" · Below") : QString()))
                               + (it->directed && it->heading.isNull() ? tr(" · Heading unclear") : QString());
        const QString name = metrics.elidedText(it->className.simplified(), Qt::ElideRight,
            qMax<qreal>(0, image.width() - metrics.horizontalAdvance(suffix) - 12));
        const QString label = name + suffix;
        const qreal width = qMin(image.width(), qCeil(metrics.horizontalAdvance(label)) + 12.0);
        const qreal height = qMin(image.height(), qCeil(metrics.height()) + 6.0);
        const qreal x = qBound(image.left(), bounds.left(), image.right() - width);
        const qreal preferredY = bounds.top() - height;
        const qreal y = preferredY >= image.top() ? preferredY :
                        qMin(bounds.top(), image.bottom() - height);
        const QRectF badge(x, y, width, height);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(19, 25, 31, 240));
        painter.drawRoundedRect(badge, 3, 3);
        painter.setPen(edge);
        painter.drawText(badge.adjusted(6, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft |
                         Qt::TextSingleLine, label);
    }
    painter.restore();
}

void ImageViewer::HighlightObject(const QPolygonF& outline)
{
    m_highlightedObject->setPolygon(outline);
    m_highlightedObject->setVisible(!outline.isEmpty());
}

void ImageViewer::DrawRecangles(QList<QRect> rects)
{
    for(int i = 0; i < rectItems.count(); i++)
    {
        if (i < rects.count())
        {
            rectItems.at(i)->setRect(rects.at(i));
            rectItems.at(i)->setVisible(true);
            continue;
        }

        rectItems.at(i)->setVisible(false);
    }
}

void ImageViewer::DrawPolygons(QList<QPolygonF> polygons)
{
    visiblePolygon = polygons.count();
    for(int i = 0; i < polygonItems.count(); i++)
    {
        if (i < visiblePolygon)
        {
            polygonItems.at(i)->setPolygon(polygons.at(i));
            polygonItems.at(i)->setVisible(true);
            continue;
        }

        polygonItems.at(i)->setVisible(false);
    }
}

void ImageViewer::DrawTexts(QMap<QString, QPointF> texts)
{
    visibleText = texts.count();
    for (int i = 0; i < textItems.count(); i++)
    {
        if (i < visibleText)
        {
            textItems.at(i)->setPlainText(texts.keys().at(i));
            textItems.at(i)->setPos(texts.values().at(i));
            textItems.at(i)->setVisible(true);
            continue;
        }

        textItems.at(i)->setVisible(false);
    }
}

void ImageViewer::TurnOnTool(bool value)
{
    cLine.SetVisible(value);
    cRect.SetVisible(value);
    cPoint.SetVisible(value);
    cPoint2.SetVisible(value);
    cQuadangle.SetVisible(value);
    cArea.SetVisible(value);
    viewport()->update();
}

void ImageViewer::TurnOnObjects(bool value)
{
    m_showDetectionBoxes = value;
    viewport()->update();
    for( int i = 0; i < MAX_DRAWING_OBJECT_NUMBER; i++)
    {
        if (i < visiblePolygon)
            polygonItems.at(i)->setVisible(value);

        if (i < visibleText)
            textItems.at(i)->setVisible(value);
    }
}

void ImageViewer::SetPointTitles(QString p1Text, QString p2Text)
{
    cPoint.SetText(p1Text);
    cPoint2.SetText(p2Text);
}

void ImageViewer::setMappingMarker(std::optional<QPointF> pixel)
{
    m_mappingMarker = pixel;
    viewport()->update();
}

QPointF ImageViewer::GetPoint1()
{
    return cPoint.GetValue();
}

QPointF ImageViewer::GetPoint2()
{
    return cPoint2.GetValue();
}

QSize ImageViewer::GetImageSize()
{
    return QSize(imgWidth, imgHeight);
}

float ImageViewer::GetRatio()
{
    return CurrentZoom;
}

void ImageViewer::SelectRectTool()
{
    selectedTool = RECTANGLE_TOOL;

    setMoveHand(false);

    TurnOnTool(false);

    cRect.SetVisible(true);
}

void ImageViewer::SelectLineTool()
{
    if (IsCalibVisible == false)
        return;

    selectedTool = LINE_TOOL;

    setMoveHand(false);

    TurnOnTool(false);

    cLine.SetVisible(true);
}

void ImageViewer::SelectPointTool()
{
    if (IsCalibVisible == false)
        return;

    selectedTool = POINT_TOOL;

    selectedPoint = 0;

    setMoveHand(false);

    TurnOnTool(false);

    cPoint.SetVisible(true);
    cPoint2.SetVisible(true);
}

void ImageViewer::SelectQuadrangleTool()
{
    if (IsCalibVisible == false)
        return;

    selectedTool = QUADRANGLE_TOOL;

    setCursor(Qt::ArrowCursor);

    setMoveHand(false);

    TurnOnTool(false);

    cQuadangle.SetVisible(true);
}

void ImageViewer::SelectAreaTool()
{
    if (IsCalibVisible == false)
        return;

    selectedTool = AREA_TOOL;

    setCursor(Qt::ArrowCursor);

    TurnOnTool(false);

    cArea.SetVisible(true);

    setMoveHand(false);
}

void ImageViewer::SelectMappingTool()
{
    if (IsCalibVisible == false)
        return;

    selectedTool = MAPPING_TOOL;
    TurnOnTool(false);
    setMoveHand(false);
    viewport()->setCursor(Qt::CrossCursor);
    viewport()->setMouseTracking(true);
}

void ImageViewer::SelectNoTool()
{
    if (selectedTool == MAPPING_TOOL) {
        viewport()->unsetCursor();
        viewport()->setMouseTracking(false);
        setMappingMarker({});
    }
    selectedTool = NO_TOOL;

//    setCursor(Qt::OpenHandCursor);

    setMoveHand(true);
    TurnOnTool(false);

    emit selectedNoTool();
}

void ImageViewer::drawForeground(QPainter* painter, const QRectF& exposed)
{
    QGraphicsView::drawForeground(painter, exposed);
    if (cArea.IsVisible() && !ImageItem->pixmap().isNull())
        CropOverlay::paint(*painter, ImageItem->sceneBoundingRect(), cArea.GetValue());
    if (m_showDetectionBoxes && !m_detectionBoxes.isEmpty() && !ImageItem->pixmap().isNull())
        paintDetectionBoxes(*painter);
    if (selectedTool != MAPPING_TOOL || !m_mappingMarker || ImageItem->pixmap().isNull())
        return;

    const QPointF center = viewportTransform().map(ImageItem->mapToScene(*m_mappingMarker));
    painter->save();
    painter->resetTransform();
    painter->setRenderHint(QPainter::Antialiasing);
    for (const auto& pen : {QPen(QColor(QStringLiteral("#10202b")), 4),
                            QPen(QColor(QStringLiteral("#6ce8ff")), 1.5)}) {
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(center, 5, 5);
        painter->drawLine(center + QPointF(-10, 0), center + QPointF(-5, 0));
        painter->drawLine(center + QPointF(5, 0), center + QPointF(10, 0));
        painter->drawLine(center + QPointF(0, -10), center + QPointF(0, -5));
        painter->drawLine(center + QPointF(0, 5), center + QPointF(0, 10));
    }
    painter->restore();
}

void ImageViewer::wheelEvent(QWheelEvent *e)
{
//    setCursor(Qt::ClosedHandCursor);

    if (e->modifiers() & Qt::ControlModifier) {
        if (e->angleDelta().y() > 0)
            ZoomIn(1.25);
        else
            ZoomOut(1.25);
        e->accept();
    } else {
        QGraphicsView::wheelEvent(e);
    }
}

void ImageViewer::mousePressEvent(QMouseEvent *event)
{
    if (selectedTool == MAPPING_TOOL && event->button() == Qt::LeftButton) {
        if (const auto pixel = mappingPixel(event->pos()))
            emit changedMappingPoint(*pixel);
        event->accept();
        return;
    }
    QGraphicsView::mousePressEvent(event);

    if (event->buttons() == Qt::RightButton)
    {
        processRightPressEvent();
    }

    if (event->buttons() != Qt::LeftButton)
        return;

    mousePressed = true;

    QPoint mousePosOnImage = getMousePositionOnImage(event);
    QPointF mousePosOnScene = mapToScene(event->pos());

    processQuadanglePressEvent(mousePosOnImage);

    processAreaPressEvent(mousePosOnImage);

    processRectPressEvent(mousePosOnImage);

    processLinePressEvent(mousePosOnScene);

    processPointPressEvent(mousePosOnImage);

}

void ImageViewer::mouseMoveEvent(QMouseEvent *event)
{
    if (selectedTool == MAPPING_TOOL) {
        const auto pixel = mappingPixel(event->pos());
        emit mappingPointerMoved(pixel.value_or(QPointF()), pixel.has_value());
        event->accept();
        return;
    }
//    if (event->buttons() == Qt::MiddleButton)
//    {
//        setDragMode(QGraphicsView::RubberBandDrag);
//        setInteractive(true);

//        QGraphicsView::mouseMoveEvent(event);

//        return;
//    }
//    else
//    {
//        setDragMode(QGraphicsView::ScrollHandDrag);
//        setInteractive(false);
//    }

//    if (event->buttons() == Qt::LeftButton)
//    {

//    }

    QPointF mousePosOnScene = mapToScene(event->pos());

    if (mousePressed == false)
        return;

    if (event->type() == QEvent::MouseMove)
    {
        if (selectedTool == RECTANGLE_TOOL)
        {
            cRect.SetPoint2(mousePosOnScene);
//            mRect.setBottomRight(event->pos());
        }

        if (selectedTool == LINE_TOOL && IsCalibVisible == true)
        {
            cLine.SetPoint2(mousePosOnScene);
            //emit LineChanged(mLine.p1(), mLine.p2());
//                emit DistanceChanged(mLine.length());
        }

        if (selectedTool == POINT_TOOL && IsCalibVisible == true)
        {
//            mPoint = event->pos();
        }

        if (selectedTool == QUADRANGLE_TOOL)
        {
            if (transPointOrder > -1)
            {
                cQuadangle.SetPoint(mousePosOnScene, transPointOrder);
//                mQuadrangle[transPointOrder] = event->pos();
//                emit QuadrangleChanged(mQuadrangle[0], mQuadrangle[1], mQuadrangle[2], mQuadrangle[3]);
            }
        }

        if (selectedTool == AREA_TOOL)
        {
            if (processPointOrder == 1)
                cArea.SetTopLeft(mousePosOnScene);
            else if (processPointOrder == 2)
                cArea.SetBottomRight(mousePosOnScene);
            if (processPointOrder > 0)
                viewport()->update();
        }
    }

    QGraphicsView::mouseMoveEvent(event);
}

void ImageViewer::mouseReleaseEvent(QMouseEvent *event)
{
    if (selectedTool == MAPPING_TOOL && event->button() == Qt::LeftButton) {
        event->accept();
        return;
    }
    QGraphicsView::mouseReleaseEvent(event);

    mousePressed = false;
    if (selectedTool == RECTANGLE_TOOL)
    {
        VariableManager::instance().updateVarScoped(ProjectName, Prefix + "Rectangle", cRect.GetValue());
        emit changedRect(cRect.GetValue());
    }

    if (selectedTool == LINE_TOOL && IsCalibVisible == true)
    {
        emit changedLine(cLine.GetValue());
    }

    if (selectedTool == QUADRANGLE_TOOL)
    {
        VariableManager::instance().updateVarScoped(ProjectName, Prefix + "Quadangle", cQuadangle.GetPolygon());
        emit changedQuadrangle(cQuadangle.GetPolygon());
    }

    if (selectedTool == AREA_TOOL)
    {
        VariableManager::instance().updateVarScoped(ProjectName, Prefix + "Area", cArea.GetValue());
        emit changedArea(cArea.GetValue());

//        SoftwareLog(QString("Crop top left: x = %1, y = %2").arg(cArea.GetValue().topLeft().x()).arg(cArea.GetValue().topLeft().y()));
//        SoftwareLog(QString("Crop bottom right: x = %1, y = %2").arg(cArea.GetValue().bottomRight().x()).arg(cArea.GetValue().bottomRight().y()));

    }

    update();
}

void ImageViewer::changeToolIconInArea(QIcon icon)
{
    QPixmap pm = icon.pixmap(20, 20);
    QPixmap pm2 = QPixmap(20, 20);
    pm2.fill(Qt::transparent);

    QPainter painter(&pm2);
    painter.drawPixmap(0, 0, pm);

    QCursor cursorTarget = QCursor(pm2);
    setCursor(cursorTarget);
}

QPoint ImageViewer::getMousePositionOnImage(QMouseEvent *event)
{
//    if (QGraphicsPixmapItem *item = qgraphicsitem_cast<QGraphicsPixmapItem *>(itemAt(event->pos())))
    if (ImageItem != NULL)
    {
        QPointF p = ImageItem->mapFromScene(mapToScene(event->pos()));
        QPoint pixel_pos = p.toPoint();
        return pixel_pos;
    }
    else
    {
        return QPoint(-1, -1);
    }
}

void ImageViewer::setMoveHand(bool value)
{
    if (value == false)
    {
        setDragMode(QGraphicsView::NoDrag);
        QApplication::restoreOverrideCursor();
//        setInteractive(true);
    }
    else
    {
        setDragMode(QGraphicsView::ScrollHandDrag);
//        setInteractive(false);
    }
}

void ImageViewer::processRightPressEvent()
{
    if (selectedTool == MAPPING_TOOL && m_mappingMarker) {
        emit mappingPointUnpinned();
    }
    else if (selectedTool == POINT_TOOL)
    {
        if (selectedPoint == 0)
            selectedPoint = 1;
        else
        {
            selectedPoint = 0;
            SelectNoTool();
        }
    }
    else
    {
        SelectNoTool();
    }
}

void ImageViewer::processQuadanglePressEvent(QPoint mousePos)
{
    if (IsQuadrangleEnable == false)
    {
        transPointOrder = -1;
        for (int i = 0; i < 4; i++)
        {
            if (cQuadangle.IsOverPoint(mousePos, i))
            {
                transPointOrder = i;
//                lastSelectedTool = selectedTool;
//                lastCursorIcon = cursor().pixmap();

//                SelectQuadrangleTool();

                break;
            }
        }
    }
}

void ImageViewer::processAreaPressEvent(QPoint mousePos)
{
    processPointOrder = cArea.OverPoint(mousePos);

//    if (processPointOrder > -1)
//    {
//        lastSelectedTool = selectedTool;
//        lastCursorIcon = cursor().pixmap();

//        SelectAreaTool();
//    }
}

void ImageViewer::processRectPressEvent(QPoint mousePos)
{
    if (selectedTool == RECTANGLE_TOOL)
    {
//        mRect.setTopLeft(mousePos);
//        mRect.setBottomRight(mousePos);
        cRect.SetPoint1(mousePos);
        cRect.SetPoint2(mousePos);
    }
}

void ImageViewer::processPointPressEvent(QPoint mousePos)
{
    if (selectedTool == POINT_TOOL && IsCalibVisible == true)
    {
        if (selectedPoint == 0)
        {
            cPoint.SetValue(mousePos);

            selectedPoint = 1;
        }
        else
        {
            cPoint2.SetValue(mousePos);

            selectedPoint = 0;
        }

        VariableManager::instance().updateVarScoped(ProjectName, Prefix + "Point1", cPoint.GetValue());
        VariableManager::instance().updateVarScoped(ProjectName, Prefix + "Point2", cPoint2.GetValue());
        emit changedPoints(cPoint.GetValue(), cPoint2.GetValue());
    }
}

void ImageViewer::processLinePressEvent(QPointF mousePos)
{
    if (selectedTool == LINE_TOOL && IsCalibVisible == true)
    {
        cLine.SetPoint1(mousePos);
        cLine.SetPoint2(mousePos);

        //emit LineChanged(mLine.p1(), mLine.p2());
//        DistanceChanged(mLine.length());
    }
}

std::optional<QPointF> ImageViewer::mappingPixel(QPoint viewportPosition) const
{
    if (ImageItem->pixmap().isNull())
        return std::nullopt;
    const auto pixel = ImageItem->mapFromScene(mapToScene(viewportPosition));
    const auto bounds = ImageItem->boundingRect();
    return bounds.contains(pixel) && pixel.x() < bounds.right() && pixel.y() < bounds.bottom()
        ? std::optional<QPointF>(pixel) : std::nullopt;
}

void ImageViewer::keyPressEvent(QKeyEvent* event)
{
    if (selectedTool == MAPPING_TOOL && event->key() == Qt::Key_Escape) {
        SelectNoTool();
        event->accept();
        return;
    }
    QGraphicsView::keyPressEvent(event);
}

bool ImageViewer::viewportEvent(QEvent* event)
{
    if (event->type() == QEvent::Leave && selectedTool == MAPPING_TOOL)
        emit mappingPointerMoved({}, false);
    return QGraphicsView::viewportEvent(event);
}

void ImageViewer::drawStrokeLine(QLineF line)
{

}

bool ImageViewer::isInRange(QPolygonF poly)
{
    foreach(QPointF p, poly)
    {
        if (p.x() > 1 || p.y() > 1)
            return false;
    }

    return true;
}

void ImageViewer::updateScale(float scale)
{
    cPoint.Scale(scale);
    cRect.Scale(scale);
    cQuadangle.Scale(scale);
    cArea.Scale(scale);
    viewport()->update();
}
