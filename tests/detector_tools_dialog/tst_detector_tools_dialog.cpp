#include "ColorSampleView.h"
#include "DetectorToolsDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QTest>

namespace
{

// A grey table with two red discs and one blue disc, 30 px in radius.
QPixmap scene()
{
    QImage image(400, 300, QImage::Format_RGB888);
    image.fill(QColor(120, 120, 120));
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(220, 30, 30));
    painter.drawEllipse(QPointF(80, 80), 30, 30);
    painter.drawEllipse(QPointF(300, 200), 30, 30);
    painter.setBrush(QColor(30, 60, 220));
    painter.drawEllipse(QPointF(200, 150), 30, 30);
    painter.end();
    return QPixmap::fromImage(image);
}

struct FakeHost
{
    bool available = true;
    bool roiMaps = true;
    QList<quint64> requests;
    quint64 next = 40;

    DetectorToolsDialog::Host host()
    {
        DetectorToolsDialog::Host result;
        result.available = [this] { return available; };
        // Work millimetres equal image pixels here.
        result.pickRoiPixels = [this](const QRectF& bounds)
        { return roiMaps && bounds.isValid() ? QPolygonF(bounds) : QPolygonF(); };
        result.captureImage = [this]
        {
            requests << ++next;
            return next;
        };
        return result;
    }
};

DetectorTools::Tool circleTool(int id, const QString& label)
{
    DetectorTools::Tool tool;
    tool.id = id;
    tool.label = label;
    tool.method = DetectorTools::Tool::Circle;
    tool.minRadius = 20;
    tool.maxRadius = 40;
    return tool;
}

template <typename T> T* child(QObject& dialog, const char* name)
{
    auto* found = dialog.findChild<T*>(QLatin1String(name));
    if (!found)
        qFatal("missing %s", name);
    return found;
}

QString status(QObject& dialog)
{
    return child<QLabel>(dialog, "detectorToolsStatus")->text();
}

QPushButton* saveButton(QDialog& dialog)
{
    for (auto* button : dialog.findChildren<QPushButton*>())
        if (button->text().contains("Save"))
            return button;
    return nullptr;
}

} // namespace

class DetectorToolsDialogTest : public QObject
{
    Q_OBJECT

private slots:
    void opensWithTheSavedToolsAndRoi();
    void captureWaitsForItsOwnImage();
    void captureFailureAndTimeout();
    void addSampleTestAndSave();
    void methodsChangeWhatIsRequired();
    void removeLastToolAsksForOne();
    void roiThatCannotBeMappedBlocksSaving();
    void unavailableCameraDisablesEverything();
};

void DetectorToolsDialogTest::opensWithTheSavedToolsAndRoi()
{
    FakeHost fake;
    DetectorTools::Tool off = circleTool(4, "Spare");
    off.enabled = false;
    DetectorToolsDialog dialog("Tray", {circleTool(3, "Cap"), off}, 5, QRectF(10, 20, 100, 50),
                               fake.host());
    QCOMPARE(dialog.windowTitle(), QString("Detector Tools — Tray"));
    auto* list = child<QListWidget>(dialog, "detectorToolsList");
    QCOMPARE(list->count(), 2);
    QCOMPARE(list->item(0)->text(), QString("3 · Cap"));
    QCOMPARE(list->item(1)->text(), QString("4 · Spare (off)"));
    QCOMPARE(list->currentRow(), 0);
    QCOMPARE(child<QLineEdit>(dialog, "detectorToolsName")->text(), QString("Cap"));
    QCOMPARE(child<QComboBox>(dialog, "detectorToolsMethod")->currentIndex(), 2);
    QCOMPARE(child<QSpinBox>(dialog, "detectorToolsMaxRadius")->value(), 40);
    QVERIFY(child<QCheckBox>(dialog, "detectorToolsRoi")->isChecked());
    QCOMPARE(dialog.pickRoi(), QRectF(10, 20, 100, 50));
    QCOMPARE(dialog.nextId(), 5);
    // Circle tools need no sample, so the saved tools can be saved again at once.
    QVERIFY(dialog.canSave());
    QVERIFY(fake.requests.isEmpty());
}

void DetectorToolsDialogTest::captureWaitsForItsOwnImage()
{
    FakeHost fake;
    DetectorToolsDialog dialog("Tray", {}, 1, QRectF(), fake.host());
    QCOMPARE(dialog.pickRoi(), QRectF());
    auto* add = child<QPushButton>(dialog, "detectorToolsAdd");
    auto* capture = child<QPushButton>(dialog, "detectorToolsCapture");
    QVERIFY(add->isEnabled());

    dialog.takeImage();
    QCOMPARE(fake.requests, QList<quint64>{41});
    QCOMPARE(status(dialog), QString("Capturing image…"));
    QVERIFY(!add->isEnabled());
    QVERIFY(!capture->isEnabled());
    dialog.takeImage(); // Already waiting: no second request.
    QCOMPARE(fake.requests.size(), 1);

    dialog.imageReady(40, scene());
    dialog.imageFailed(40, "stale");
    QCOMPARE(status(dialog), QString("Capturing image…"));
    dialog.imageReady(41, scene());
    QCOMPARE(status(dialog), QString("Add a tool to start."));
    QVERIFY(add->isEnabled());
    QVERIFY(capture->isEnabled());
    dialog.imageReady(41, QPixmap()); // The request is answered; a repeat is ignored.
    QVERIFY(!child<QPushButton>(dialog, "detectorToolsTest")->isEnabled());
}

void DetectorToolsDialogTest::captureFailureAndTimeout()
{
    FakeHost fake;
    DetectorToolsDialog dialog("Tray", {}, 1, QRectF(), fake.host());
    dialog.takeImage();
    dialog.imageFailed(41, "Camera busy");
    QCOMPARE(status(dialog), QString("Camera busy"));
    QVERIFY(child<QPushButton>(dialog, "detectorToolsCapture")->isEnabled());

    child<QPushButton>(dialog, "detectorToolsCapture")->click();
    QCOMPARE(fake.requests.size(), 2);
    QTRY_COMPARE_WITH_TIMEOUT(status(dialog),
                              QString("No image received. Try Capture image again."),
                              DetectorToolsDialog::CaptureTimeoutMs + 2000);
    dialog.imageReady(42, scene()); // Too late: the request was given up.
    QCOMPARE(status(dialog), QString("No image received. Try Capture image again."));
}

void DetectorToolsDialogTest::addSampleTestAndSave()
{
    FakeHost fake;
    DetectorToolsDialog dialog("Tray", {}, 7, QRectF(), fake.host());
    dialog.takeImage();
    dialog.imageReady(41, scene());

    child<QPushButton>(dialog, "detectorToolsAdd")->click();
    QCOMPARE(dialog.nextId(), 8);
    QCOMPARE(dialog.tools().size(), 1);
    QCOMPARE(dialog.tools()[0].id, 7);
    QCOMPARE(child<QListWidget>(dialog, "detectorToolsList")->item(0)->text(),
             QString("7 · Type 7"));
    QCOMPARE(status(dialog), QString("Sample one whole object before testing or saving."));
    // A color tool without a sample cannot be tested or saved.
    QVERIFY(!dialog.canSave());
    QVERIFY(!saveButton(dialog)->isEnabled());
    QVERIFY(!child<QPushButton>(dialog, "detectorToolsTest")->isEnabled());

    auto* name = child<QLineEdit>(dialog, "detectorToolsName");
    name->setText("Red");
    emit name->textEdited("Red");
    QCOMPARE(dialog.tools()[0].label, QString("Red"));

    auto* sample = child<QPushButton>(dialog, "detectorToolsSample");
    QVERIFY(sample->isEnabled());
    sample->click();
    QCOMPARE(status(dialog), QString("Box one whole object, with a little background around it."));
    emit child<ColorSampleView>(dialog, "")->boxSelected(QRect(40, 40, 80, 80));
    QTRY_COMPARE(status(dialog),
                 QString("Sample saved in this tool. Test tools to check the result."));
    QVERIFY(!dialog.tools()[0].mask.isEmpty());
    QVERIFY(dialog.canSave());
    QVERIFY(saveButton(dialog)->isEnabled());

    child<QPushButton>(dialog, "detectorToolsTest")->click();
    QTRY_COMPARE(status(dialog), QString("2 detected · 0 ambiguous"));

    // A box on bare table gives no sample and keeps the one the tool has.
    const QList<int> mask = dialog.tools()[0].mask;
    sample->click();
    emit child<ColorSampleView>(dialog, "")->boxSelected(QRect(130, 230, 30, 30));
    QTRY_COMPARE(status(dialog),
                 QString("No clear sample. Box one whole object with visible background."));
    QCOMPARE(dialog.tools()[0].mask, mask);
}

void DetectorToolsDialogTest::methodsChangeWhatIsRequired()
{
    FakeHost fake;
    DetectorToolsDialog dialog("Tray", {}, 1, QRectF(), fake.host());
    child<QPushButton>(dialog, "detectorToolsAdd")->click();
    auto* method = child<QComboBox>(dialog, "detectorToolsMethod");
    auto* threshold = child<QSpinBox>(dialog, "detectorToolsThreshold");
    auto* tolerance = child<QSpinBox>(dialog, "detectorToolsTolerance");

    method->setCurrentIndex(1); // Intensity: the threshold is the mask.
    QVERIFY(threshold->isVisibleTo(&dialog));
    QVERIFY(!tolerance->isVisibleTo(&dialog));
    threshold->setValue(90);
    child<QCheckBox>(dialog, "detectorToolsDark")->setChecked(true);
    QCOMPARE(dialog.tools()[0].mask, QList<int>{90});
    QVERIFY(dialog.tools()[0].inverted);
    QVERIFY(dialog.canSave());

    method->setCurrentIndex(0); // Back to color: the intensity mask is dropped.
    QVERIFY(dialog.tools()[0].mask.isEmpty());
    QVERIFY(!dialog.tools()[0].inverted);
    QVERIFY(!dialog.canSave());

    method->setCurrentIndex(2); // Circle: the radius range must be open.
    QCOMPARE(dialog.tools()[0].method, DetectorTools::Tool::Circle);
    QVERIFY(child<QSpinBox>(dialog, "detectorToolsEdge")->isVisibleTo(&dialog));
    auto* minRadius = child<QSpinBox>(dialog, "detectorToolsMinRadius");
    auto* maxRadius = child<QSpinBox>(dialog, "detectorToolsMaxRadius");
    minRadius->setValue(30);
    maxRadius->setValue(30);
    QVERIFY(!dialog.canSave());
    maxRadius->setValue(31);
    QVERIFY(dialog.canSave());

    auto* name = child<QLineEdit>(dialog, "detectorToolsName");
    name->setText("  ");
    emit name->textEdited("  ");
    QVERIFY(!dialog.canSave());

    // A disabled tool does not count, and no enabled tool means nothing to save.
    child<QCheckBox>(dialog, "detectorToolsEnabled")->setChecked(false);
    QCOMPARE(child<QListWidget>(dialog, "detectorToolsList")->item(0)->text(),
             QString("1 ·    (off)"));
    QVERIFY(!dialog.canSave());
}

void DetectorToolsDialogTest::removeLastToolAsksForOne()
{
    FakeHost fake;
    DetectorToolsDialog dialog("Tray", {circleTool(1, "A"), circleTool(2, "B")}, 3, QRectF(),
                               fake.host());
    auto* list = child<QListWidget>(dialog, "detectorToolsList");
    auto* remove = child<QPushButton>(dialog, "detectorToolsRemove");
    list->setCurrentRow(1);
    remove->click();
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->currentRow(), 0);
    QCOMPARE(status(dialog), QString());
    remove->click();
    QCOMPARE(list->count(), 0);
    QCOMPARE(status(dialog), QString("Add a tool to start."));
    QVERIFY(!remove->isEnabled());
    QVERIFY(!child<QLineEdit>(dialog, "detectorToolsName")->isVisibleTo(&dialog));
    QVERIFY(!dialog.canSave());
    // Removed IDs are not handed out again.
    child<QPushButton>(dialog, "detectorToolsAdd")->click();
    QCOMPARE(dialog.tools()[0].id, 3);
}

void DetectorToolsDialogTest::roiThatCannotBeMappedBlocksSaving()
{
    FakeHost fake;
    DetectorToolsDialog dialog("Tray", {circleTool(1, "A")}, 2, QRectF(), fake.host());
    auto* roi = child<QCheckBox>(dialog, "detectorToolsRoi");
    QVERIFY(!roi->isChecked());
    QVERIFY(dialog.canSave());
    roi->setChecked(true);
    // The fields start at zero, an empty area that does not map.
    QVERIFY(!dialog.canSave());
    const auto fields = dialog.findChildren<QDoubleSpinBox*>();
    QCOMPARE(fields.size(), 4);
    fields[1]->setValue(50); // Max X
    fields[3]->setValue(40); // Max Y
    QCOMPARE(dialog.pickRoi(), QRectF(0, 0, 50, 40));
    QVERIFY(dialog.canSave());
    fake.roiMaps = false;
    QVERIFY(!dialog.canSave());
}

void DetectorToolsDialogTest::unavailableCameraDisablesEverything()
{
    FakeHost fake;
    DetectorToolsDialog dialog("Tray", {circleTool(1, "A")}, 2, QRectF(), fake.host());
    fake.available = false;
    QVERIFY(!dialog.canSave());
    dialog.takeImage();
    QVERIFY(fake.requests.isEmpty());
    // Any change refreshes the buttons.
    child<QSpinBox>(dialog, "detectorToolsEdge")->setValue(120);
    for (const char* name : {"detectorToolsCapture", "detectorToolsAdd", "detectorToolsRemove"})
        QVERIFY2(!child<QPushButton>(dialog, name)->isEnabled(), name);
    QVERIFY(!child<QListWidget>(dialog, "detectorToolsList")->isEnabled());
    QVERIFY(!saveButton(dialog)->isEnabled());
}

QTEST_MAIN(DetectorToolsDialogTest)
#include "tst_detector_tools_dialog.moc"
