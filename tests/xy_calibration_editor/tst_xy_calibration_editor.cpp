#include "HomographyImageView.h"
#include "VariableManager.h"
#include "XYCalibrationEditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QTest>
#include <QToolButton>
#include <QVBoxLayout>
#include <memory>

namespace
{

const QString Project = QStringLiteral("xy_calibration_editor_test");
const QString Source = QStringLiteral("Cell.Vision.detect0.media");

struct FakeHost
{
    QString source = Source;
    quint64 epoch = 3;
    bool editable = true;
    bool ready = true;
    quint64 revision = 7;
    bool preview = false;
    QList<bool> previewCalls;
    QList<quint64> captures;
    quint64 nextTicket = 100;
    bool robot = false;
    bool idle = true;
    QList<quint64> reads;
    quint64 nextRead = 500;
    bool accept = true;
    struct Applied
    {
        QTransform transform;
        bool similarity = false;
        QString method;
        bool flip = false;
        QSize size;
    };
    QList<Applied> applied;
    QStringList messages;
    int closed = 0;

    XYCalibrationEditor::Host host()
    {
        XYCalibrationEditor::Host result;
        result.project = [] { return Project; };
        result.sourceKey = [this] { return source; };
        result.inputEpoch = [this] { return epoch; };
        result.editable = [this] { return editable; };
        result.inputReady = [this] { return ready && editable; };
        result.pipelineRevision = [this] { return revision; };
        result.previewRunning = [this] { return preview; };
        result.setPreview = [this](bool run)
        {
            previewCalls << run;
            preview = run;
        };
        result.captureImage = [this]
        {
            captures << ++nextTicket;
            return nextTicket;
        };
        result.robotSelected = [this] { return robot; };
        result.robotIdle = [this] { return idle; };
        result.readPosition = [this]
        {
            reads << ++nextRead;
            return nextRead;
        };
        result.cameraName = [] { return QStringLiteral("Camera 1"); };
        result.profile = [] { return QStringLiteral("detect0"); };
        result.applyMapping = [this](const QTransform& transform, bool similarity,
                                     const QString& method, bool flip, QSize size)
        {
            applied << Applied{transform, similarity, method, flip, size};
            return accept;
        };
        result.showMessage = [this](const QString& text) { messages << text; };
        result.close = [this] { ++closed; };
        return result;
    }
};

// The page RobotWindow builds: a method box above the editor pane.
struct Page
{
    QWidget widget;
    QComboBox* method = nullptr;
    XYCalibrationEditor* editor = nullptr;

    Page(FakeHost& fake, int methodIndex = 0)
    {
        auto* layout = new QVBoxLayout(&widget);
        method = new QComboBox(&widget);
        method->addItems({"4-Point Planar", "2-Point Similarity"});
        method->setCurrentIndex(methodIndex);
        layout->addWidget(method);
        auto* pane = new QWidget(&widget);
        layout->addWidget(pane, 1);
        editor = new XYCalibrationEditor(pane, method, fake.host());
        widget.resize(900, 600);
        widget.show();
    }

    HomographyImageView* image() const
    {
        return widget.findChild<HomographyImageView*>("homographyImage");
    }
    QLabel* status() const
    {
        return widget.findChild<QLabel*>("homographyStatus");
    }
    QPushButton* apply() const
    {
        return widget.findChild<QPushButton*>("detectorXYApplyMapping");
    }
    QPushButton* record() const
    {
        return widget.findChild<QPushButton*>("recordCalibrationXY");
    }
    QPushButton* capture() const
    {
        return widget.findChild<QPushButton*>("homographyCaptureImage");
    }
    QToolButton* verify() const
    {
        return widget.findChild<QToolButton*>("homographyVerify");
    }
    QDoubleSpinBox* tolerance() const
    {
        return widget.findChild<QDoubleSpinBox*>();
    }
    QLineEdit* field(const QString& name) const
    {
        for (auto* edit : widget.findChildren<QLineEdit*>())
            if (edit->accessibleName() == name)
                return edit;
        return nullptr;
    }
    QLineEdit* x(int i) const
    {
        return field(QString("Reference %1 robot X in millimeters").arg(i + 1));
    }
    QLineEdit* y(int i) const
    {
        return field(QString("Reference %1 robot Y in millimeters").arg(i + 1));
    }
    QLineEdit* checkX() const
    {
        return field("Independent point measured X (mm)");
    }
    QLineEdit* checkY() const
    {
        return field("Independent point measured Y (mm)");
    }

    // Robot XY is image XY shifted by (-17.25, +5).
    void pick(int i, QPointF pixel, bool typeXY = true)
    {
        image()->setReference(i, pixel);
        emit image() -> referencePicked(i, pixel);
        if (typeXY)
        {
            x(i)->setText(QString::number(pixel.x() - 17.25));
            y(i)->setText(QString::number(pixel.y() + 5));
        }
    }
};

QPixmap frame(QSize size = {100, 80})
{
    QPixmap pixmap(size);
    pixmap.fill(Qt::darkGray);
    return pixmap;
}

const QVector<QPointF> Marks{{10, 10}, {80, 10}, {80, 70}, {10, 70}};

} // namespace

class XYCalibrationEditorTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }
    void cleanup()
    {
        VariableManager::instance().removeVarScoped(Project, QString());
    }

    void captureWaitsForItsOwnImageAndPausesPreview()
    {
        FakeHost fake;
        fake.preview = true;
        Page page(fake);
        page.editor->captureImage();
        QCOMPARE(fake.captures.size(), 1);
        QCOMPARE(fake.previewCalls, QList<bool>{false});
        QCOMPARE(page.status()->text(), QString("Capturing image…"));
        QVERIFY(!page.capture()->isEnabled());

        page.editor->captureImage();
        QCOMPARE(fake.captures.size(), 1);
        page.editor->imageReady(fake.captures.first() + 1, frame());
        QVERIFY(!page.image()->hasFrame());
        page.editor->imageReady(fake.captures.first(), frame());
        QVERIFY(page.image()->hasFrame());
        QCOMPARE(fake.previewCalls, (QList<bool>{false, true}));
        QCOMPARE(page.status()->text(), QString("Click reference 1 on the image."));
        QVERIFY(page.capture()->isEnabled());
    }

    void captureFailsWhenTheInputChangesOrNoImageComes()
    {
        FakeHost fake;
        Page page(fake);
        page.editor->captureImage();
        ++fake.revision;
        page.editor->imageReady(fake.captures.last(), frame());
        QVERIFY(!page.image()->hasFrame());
        QCOMPARE(page.status()->text(), QString("Detector input changed. Capture a new image."));

        page.editor->captureImage();
        page.editor->imageFailed(fake.captures.last(), "Camera closed.");
        QCOMPARE(page.status()->text(), QString("Camera closed."));

        page.editor->captureImage();
        QTRY_COMPARE_WITH_TIMEOUT(page.status()->text(),
                                  QString("No image received. Try Capture image again."),
                                  XYCalibrationEditor::CaptureTimeoutMs + 2000);
        page.editor->imageReady(fake.captures.last(), frame());
        QVERIFY(!page.image()->hasFrame());
    }

    void planarMappingNeedsFourPairsAndIsSaved()
    {
        FakeHost fake;
        Page page(fake);
        page.editor->captureImage();
        page.editor->imageReady(fake.captures.last(), frame());
        for (int i = 0; i < 3; ++i)
            page.pick(i, Marks[i]);
        QVERIFY(!page.apply()->isEnabled());
        page.pick(3, Marks[3], false);
        QCOMPARE(page.status()->text(), QString("Enter the measured X and Y for P4."));
        page.x(3)->setText(QString::number(Marks[3].x() - 17.25));
        page.y(3)->setText(QString::number(Marks[3].y() + 5));
        QVERIFY(page.apply()->isEnabled());
        QCOMPARE(page.status()->text(), QString("Ready to apply. Check point is optional."));

        page.apply()->click();
        QCOMPARE(fake.applied.size(), 1);
        QVERIFY(!fake.applied[0].similarity);
        QCOMPARE(fake.applied[0].size, QSize(100, 80));
        const auto mapped = fake.applied[0].transform.map(QPointF(40, 30));
        QVERIFY(qAbs(mapped.x() - 22.75) < 1e-6 && qAbs(mapped.y() - 35) < 1e-6);
        QCOMPARE(fake.closed, 1);
        QCOMPARE(fake.messages, QStringList{"XY mapping applied to this detector and camera."});

        auto& vars = VariableManager::instance();
        const auto inputs = vars.getVarScoped(Project, Source + ".MappingInputs").toMap();
        QCOMPARE(inputs.value("kind").toString(), QString("projective"));
        QCOMPARE(inputs.value("references").toList().size(), 4);
        QVERIFY(!inputs.contains("verification"));
        QCOMPARE(vars.getVarScoped(Project, "detect0.Calibration.Mapping.PointCount").toInt(), 4);
        const auto transform = vars.getVarScoped(Project, "PerspectiveTransform").value<QTransform>();
        QVERIFY(!transform.isIdentity());
        QVERIFY(vars.containsFullKeyScoped(Project, "PerspectiveMatrix"));
        QVERIFY(!vars.snapshot(false).contains(Project + ".PerspectiveMatrix"));
        QVERIFY(vars.saveToQSettings());
        vars.removeVarScoped(Project);
        vars.loadFromQSettings();
        QCOMPARE(vars.getVarScoped(Project, "PerspectiveTransform").value<QTransform>(), transform);
        QCOMPARE(vars.getVarScoped(Project, Source + ".MappingInputs").toMap(), inputs);
        QVERIFY(!vars.containsFullKeyScoped(Project, "PerspectiveMatrix"));
    }

    void similarityUsesTwoPairsAndTheFlip()
    {
        FakeHost fake;
        Page page(fake, 1);
        page.editor->captureImage();
        page.editor->imageReady(fake.captures.last(), frame());
        QVERIFY(page.x(1)->isVisible());
        QVERIFY(!page.x(2)->isVisible());
        auto* flip = page.widget.findChild<QCheckBox*>();
        QVERIFY(flip && flip->isVisible());
        flip->setChecked(false);
        page.pick(0, Marks[0]);
        page.pick(1, Marks[2]);
        QVERIFY(page.apply()->isEnabled());
        page.apply()->click();
        QCOMPARE(fake.applied.size(), 1);
        QVERIFY(fake.applied[0].similarity);
        QVERIFY(!fake.applied[0].flip);
        QCOMPARE(fake.applied[0].method, QString("2-point similarity"));
        QVERIFY(VariableManager::instance().getVarScoped(Project, "MappingTransform").isValid());
    }

    void refusedMappingKeepsTheEditorOpen()
    {
        FakeHost fake;
        fake.accept = false;
        Page page(fake);
        page.editor->captureImage();
        page.editor->imageReady(fake.captures.last(), frame());
        for (int i = 0; i < 4; ++i)
            page.pick(i, Marks[i]);
        page.apply()->click();
        QCOMPARE(fake.applied.size(), 1);
        QCOMPARE(fake.closed, 0);
        QCOMPARE(page.status()->text(),
                 QString("Mapping not applied. Check the calibration pairs."));
        QVERIFY(
            !VariableManager::instance().containsFullKeyScoped(Project, Source + ".MappingInputs"));
    }

    void recordReadsTheRobotIntoTheSelectedPoint()
    {
        FakeHost fake;
        fake.robot = true;
        Page page(fake);
        page.editor->captureImage();
        page.editor->imageReady(fake.captures.last(), frame());
        QVERIFY(!page.record()->isEnabled());
        page.pick(0, Marks[0], false);
        QVERIFY(page.record()->isEnabled());
        QCOMPARE(page.record()->text(), QString("Record XY → P1"));
        fake.idle = false;
        page.editor->refresh();
        QVERIFY(!page.record()->isEnabled());
        fake.idle = true;
        page.editor->refresh();

        page.record()->click();
        QCOMPARE(fake.reads.size(), 1);
        QCOMPARE(page.record()->text(), QString("Reading XY…"));
        page.editor->positionReply("someone/else", "robot0", "1,2,-300", fake.reads.last());
        page.editor->positionReply(XYCalibrationEditor::PositionOwner, "robot0", "1,2,-300",
                                   fake.reads.last() + 1);
        QVERIFY(page.x(0)->text().isEmpty());
        page.editor->positionReply(XYCalibrationEditor::PositionOwner, "robot0", "-7.25,15,-300",
                                   fake.reads.last());
        QCOMPARE(page.x(0)->text(), QString("-7.25"));
        QCOMPARE(page.y(0)->text(), QString("15"));
        QVERIFY(fake.messages.isEmpty());

        // A reply that arrives after the operator picked another point is dropped.
        page.pick(1, Marks[1], false);
        page.record()->click();
        page.editor->robotSelectionChanged();
        page.editor->positionReply(XYCalibrationEditor::PositionOwner, "robot0", "62.75,15,-300",
                                   fake.reads.last());
        QVERIFY(page.x(1)->text().isEmpty());
        QCOMPARE(fake.messages,
                 QStringList{"XY was not recorded. Select the point and read again."});
    }

    void checkPointGatesApply()
    {
        FakeHost fake;
        Page page(fake);
        page.editor->captureImage();
        page.editor->imageReady(fake.captures.last(), frame());
        for (int i = 0; i < 4; ++i)
            page.pick(i, Marks[i]);
        QVERIFY(page.verify()->isEnabled());
        page.verify()->click();
        QVERIFY(!page.apply()->isEnabled());
        QVERIFY(page.status()->text().contains("Click a different mark"));
        emit page.image()->verificationPicked(QPointF(40, 30));
        QVERIFY(page.checkX()->isEnabled());
        page.checkX()->setText("999");
        page.checkY()->setText("999");
        QVERIFY(!page.apply()->isEnabled());
        QVERIFY(page.status()->text().contains("exceeds"));
        page.checkX()->setText("22.75");
        page.checkY()->setText("35");
        QVERIFY(page.apply()->isEnabled());
        QVERIFY(page.status()->text().contains("Check passed"));
        page.apply()->click();
        const auto inputs =
            VariableManager::instance().getVarScoped(Project, Source + ".MappingInputs").toMap();
        QVERIFY(inputs.contains("verification"));
        QVERIFY(VariableManager::instance().containsFullKeyScoped(
            Project, "detect0.Calibration.Mapping.VerificationErrorMm"));
    }

    void savedPointsComeBackOnTheFirstFrame()
    {
        FakeHost fake;
        {
            Page page(fake);
            page.editor->captureImage();
            page.editor->imageReady(fake.captures.last(), frame());
            for (int i = 0; i < 4; ++i)
                page.pick(i, Marks[i]);
            page.apply()->click();
        }
        VariableManager::instance().updateVarScoped(Project, Source + ".MappingKind", "projective");
        Page page(fake);
        page.editor->captureImage();
        page.editor->imageReady(fake.captures.last(), frame());
        QCOMPARE(*page.image()->reference(2), Marks[2]);
        QCOMPARE(page.x(2)->text().toDouble(), Marks[2].x() - 17.25);
        QVERIFY(page.apply()->isEnabled());

        Page other(fake);
        other.editor->captureImage();
        other.editor->imageReady(fake.captures.last(), frame({120, 80}));
        QVERIFY(!other.image()->reference(0));
        QCOMPARE(other.status()->text(),
                 QString("Saved points do not match this frame or method. Pick new references."));
    }

    void changedInputLocksTheEditor()
    {
        FakeHost fake;
        Page page(fake);
        page.editor->captureImage();
        page.editor->imageReady(fake.captures.last(), frame());
        for (int i = 0; i < 4; ++i)
            page.pick(i, Marks[i]);
        fake.source = "Cell.Vision.detect1.media";
        page.editor->refresh();
        QVERIFY(!page.apply()->isEnabled());
        QVERIFY(!page.capture()->isEnabled());
        QCOMPARE(page.status()->text(),
                 QString("Detector input changed. Close and reopen Calibrate XY."));

        fake.source = Source;
        fake.editable = false;
        page.editor->refresh();
        QVERIFY(!page.apply()->isEnabled());
        QCOMPARE(page.status()->text(),
                 QString("Stop tracking or the running program before changing the mapping."));
    }

    void shutDownDropsPendingWorkAndResumesPreview()
    {
        FakeHost fake;
        fake.robot = true;
        fake.preview = true;
        Page page(fake);
        page.editor->captureImage();
        page.editor->imageReady(fake.captures.last(), frame());
        page.pick(0, Marks[0], false);
        page.editor->captureImage();
        QCOMPARE(fake.previewCalls, (QList<bool>{false, true, false}));
        page.editor->shutDown();
        QCOMPARE(fake.previewCalls, (QList<bool>{false, true, false, true}));
        page.editor->positionReply(XYCalibrationEditor::PositionOwner, "robot0", "1,2,-300", 1);
        QVERIFY(page.x(0)->text().isEmpty());
        // The page stays visible until it is deleted; a click then must not read the robot.
        page.editor->refresh();
        QVERIFY(page.record()->isEnabled());
        page.record()->click();
        QVERIFY(fake.reads.isEmpty());

        page.widget.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel)->click();
        QCOMPARE(fake.closed, 1);
    }

    void clearImageHandsOverThePausedPreview()
    {
        FakeHost fake;
        fake.preview = true;
        Page page(fake);
        page.editor->captureImage();
        QCOMPARE(page.editor->frameSourceKey(), Source);
        QCOMPARE(page.editor->frameEpoch(), quint64(3));
        QVERIFY(page.editor->takeResumePreview());
        QVERIFY(!page.editor->takeResumePreview());
        page.editor->clearImage();
        QVERIFY(page.editor->frameSourceKey().isEmpty());
        page.editor->imageReady(fake.captures.last(), frame());
        QVERIFY(!page.image()->hasFrame());
        QCOMPARE(fake.previewCalls, QList<bool>{false});
    }
};

QTEST_MAIN(XYCalibrationEditorTest)
#include "tst_xy_calibration_editor.moc"
