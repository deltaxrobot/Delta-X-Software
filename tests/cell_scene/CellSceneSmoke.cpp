#include "CellScene.h"
#include <QTabBar>
#include "HomographyImageView.h"
#include "ImageViewer.h"
#include "RobotWindow.h"
#include "UiTheme.h"
#include <QAbstractButton>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QGroupBox>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <tuple>

namespace
{
template <typename T> T* control(RobotWindow& window, const char* name)
{
    auto* widget = window.findChild<T*>(QString::fromLatin1(name));
    if (!widget)
        qFatal("Missing test control: %s", name);
    return widget;
}

void setField(RobotWindow& w, const char* name, double value)
{
    control<QLineEdit>(w, name)->setText(QString::number(value));
}
} // namespace

class CellSceneSmoke final : public QObject
{
    Q_OBJECT
  private slots:
    void cellWorkspaceIsHiddenButSavedDirectionRemainsAvailable();
    void trackingAndCalibration();
    void removeOfflineDevicesFromProject();
    void programWorkspaceKeepsWorkerDrafts();
    void programCloseChecksAllDrafts();
};

void CellSceneSmoke::cellWorkspaceIsHiddenButSavedDirectionRemainsAvailable()
{
    const QString project = QStringLiteral("hiddenScene");
    auto& vars = VariableManager::instance();
    vars.updateBatchScoped(project, {
        {"Devices.Inventory", QStringList{"robot0", "conveyor0", "conveyor1", "encoder0"}},
        {"encoder0.EncoderType", 2},
        {"tracking0.CellConveyor", QStringLiteral("conveyor0")}
    });
    QTextEdit logSink;
    teSoftwareLog = &logSink;
    RobotWindow w(nullptr, project);
    auto* scene = control<CellScene>(w, "cellScene");
    auto* workspaces = control<QTabWidget>(w, "twModule");
    QCOMPARE(workspaces->indexOf(scene), -1);
    QVERIFY(scene->isHidden());
    auto* directions = control<QComboBox>(w, "trackingSceneConveyor");
    QCOMPARE(directions->currentData().toString(), QStringLiteral("conveyor0"));
    QCOMPARE(directions->findData(QStringLiteral("conveyor1")), -1);
    QVERIFY(directions->findData(QStringLiteral("manual")) >= 0);
}

void CellSceneSmoke::programCloseChecksAllDrafts()
{
    QTemporaryDir files;
    QVERIFY(files.isValid());
    const auto first = files.filePath("first.gcode");
    const auto second = files.filePath("second.gcode");
    const auto inAnotherProject = files.filePath("third.gcode");
    const auto makeFile = [](const QString& path) {
        QFile file(path);
        const QByteArray original = "#Original = 0";
        return file.open(QIODevice::WriteOnly) && file.write(original) == original.size();
    };
    for (const auto& path : {first, second, inAnotherProject})
        QVERIFY(makeFile(path));
    const auto read = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
    };

    QTextEdit logSink;
    teSoftwareLog = &logSink;
    const auto resetLog = qScopeGuard([] { teSoftwareLog = nullptr; });
    RobotWindow project(nullptr, "drafts-a");
    RobotWindow other(nullptr, "drafts-b");
    project.show();
    auto* worker = control<QComboBox>(project, "cbProgramThreadID");
    auto* editor = control<QTextEdit>(project, "pteGcodeArea");
    auto* title = control<QLabel>(project, "programDocumentTitle");
    auto* otherEditor = control<QTextEdit>(other, "pteGcodeArea");
    project.LoadGcode(first);
    editor->setPlainText("#First = 1");
    worker->setCurrentIndex(1);
    project.LoadGcode(second);
    editor->setPlainText("#Second = 2");
    other.LoadGcode(inAnotherProject);
    otherEditor->setPlainText("#Third = 3");

    const auto askToClose = [&](const QList<RobotWindow*>& projects,
                               QMessageBox::StandardButton answer) {
        QString promptText, error;
        bool filePickerCanceled = false;
        QTimer answerDialogs;
        connect(&answerDialogs, &QTimer::timeout, &project, [&] {
            if (auto* picker = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                filePickerCanceled = true;
                picker->reject();
            } else if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                if (box->objectName() == "unsavedProgramsOnClose") {
                    promptText = box->text();
                    box->button(answer)->click();
                } else if (auto* ok = box->button(QMessageBox::Ok)) {
                    error = box->text();
                    ok->click();
                } else {
                    box->reject();
                }
            }
        });
        answerDialogs.start(5);
        const bool canClose = RobotWindow::confirmCloseWithPrograms(
            &project, projects, "Close test", "Close?");
        return std::make_tuple(canClose, promptText, error, filePickerCanceled);
    };

    const auto [cancelClose, cancelPrompt, cancelError, canceledPicker] =
        askToClose({&project}, QMessageBox::Cancel);
    QVERIFY(!cancelClose);
    QVERIFY(cancelPrompt.contains("Worker 1: first.gcode"));
    QVERIFY(cancelPrompt.contains("Worker 2: second.gcode"));
    QVERIFY(!cancelPrompt.contains("third.gcode"));
    QCOMPARE(read(first), QString("#Original = 0"));
    QCOMPARE(worker->currentIndex(), 1);
    QCOMPARE(editor->toPlainText(), QString("#Second = 2"));

    const auto [saveClose, savePrompt, saveError, saveCanceledPicker] =
        askToClose({&project, &other}, QMessageBox::SaveAll);
    QVERIFY2(saveClose, qPrintable(saveError));
    QVERIFY(savePrompt.contains("drafts-b / Worker 1: third.gcode"));
    QCOMPARE(read(first), QString("#First = 1"));
    QCOMPARE(read(second), QString("#Second = 2"));
    QCOMPARE(read(inAnotherProject), QString("#Third = 3"));
    QCOMPARE(worker->currentIndex(), 1);
    QCOMPARE(title->text(), QString("second.gcode"));
    worker->setCurrentIndex(0);
    QCOMPARE(editor->toPlainText(), QString("#First = 1"));
    QCOMPARE(title->text(), QString("first.gcode"));

    other.LoadGcode(first);
    editor->setPlainText("#First = 10");
    otherEditor->setPlainText("#Other = 11");
    const auto [conflictClose, conflictPrompt, conflictError, conflictPicker] =
        askToClose({&project, &other}, QMessageBox::SaveAll);
    QVERIFY(!conflictClose);
    QVERIFY(conflictError.contains("same file"));
    QCOMPARE(read(first), QString("#First = 1"));
    QVERIFY(title->text().endsWith(" *"));

    const auto [discardClose, discardPrompt, discardError, discardPicker] =
        askToClose({&other}, QMessageBox::Discard);
    QVERIFY(discardClose);
    QCOMPARE(read(first), QString("#First = 1"));

    QVERIFY(QDir(files.path()).mkdir("output"));
    const auto missingDestination = files.filePath("output/missing.gcode");
    QVERIFY(makeFile(missingDestination));
    worker->setCurrentIndex(1);
    project.LoadGcode(missingDestination);
    editor->setPlainText("#Failed = 4");
    QVERIFY(QDir(files.path()).rename("output", "old-output"));
    const auto [failedClose, failedPrompt, failedError, failedPicker] =
        askToClose({&project}, QMessageBox::SaveAll);
    QVERIFY(!failedClose);
    QVERIFY(!failedError.isEmpty());
    QCOMPARE(editor->toPlainText(), QString("#Failed = 4"));
    QVERIFY(title->text().endsWith(" *"));
    QVERIFY(!QFileInfo::exists(missingDestination));

    // Test the unnamed worker in the project with no failed destination.
    auto* otherWorker = control<QComboBox>(other, "cbProgramThreadID");
    otherWorker->setCurrentIndex(otherWorker->count() - 1);
    otherEditor->setPlainText("#Unnamed = 6");
    const auto [unnamedClose, unnamedPrompt, unnamedError, unnamedPicker] =
        askToClose({&other}, QMessageBox::SaveAll);
    QVERIFY(!unnamedClose);
    QVERIFY(unnamedPicker);
    QVERIFY(unnamedPrompt.contains("Worker 2: Untitled"));
    QCOMPARE(otherEditor->toPlainText(), QString("#Unnamed = 6"));
}

void CellSceneSmoke::programWorkspaceKeepsWorkerDrafts()
{
    const QString project = QStringLiteral("program-workspace-test");
    auto& vars = VariableManager::instance();
    vars.updateVarScoped(project, "Devices.Inventory", QStringList{"robot0", "robot1"});
    QTextEdit logSink;
    teSoftwareLog = &logSink;
    {
        RobotWindow w(nullptr, project);
        w.resize(1200, 760);
        w.show();
        auto* start = control<QWidget>(w, "programStartPage");
        QVERIFY(start->isVisible());
        for (auto* button : start->findChildren<QPushButton*>())
            if (button->text() == "New program")
                button->click();
        auto* workspace = control<QWidget>(w, "programEditorWorkspace");
        QTRY_VERIFY(workspace->isVisible());
        auto* files = control<QToolButton>(w, "programFilesToggle");
        auto* browser = control<QWidget>(w, "programFilesPane");
        QVERIFY(!browser->isVisible());
        files->click();
        QVERIFY(browser->isVisible());
        files->click();
        QVERIFY(!browser->isVisible());
        auto* worker = control<QComboBox>(w, "cbProgramThreadID");
        auto* robot = control<QComboBox>(w, "programDefaultRobot");
        auto* editor = control<QTextEdit>(w, "pteGcodeArea");
        auto* title = control<QLabel>(w, "programDocumentTitle");
        QCOMPARE(worker->count(), 2);
        QCOMPARE(worker->currentText(), QString("Worker 1"));
        QCOMPARE(robot->findData("robot1"), 1);
        editor->setPlainText("#Draft.A = 23");
        QTRY_VERIFY(title->text().endsWith(" *"));
        worker->setCurrentIndex(1);
        QCOMPARE(worker->currentText(), QString("Worker 2"));
        QVERIFY(editor->toPlainText().isEmpty());
        editor->setPlainText("#Draft.B = 17");
        worker->setCurrentIndex(0);
        QCOMPARE(editor->toPlainText(), QString("#Draft.A = 23"));
        QVERIFY(title->text().endsWith(" *"));
        worker->setCurrentIndex(1);
        QCOMPARE(editor->toPlainText(), QString("#Draft.B = 17"));
        QVERIFY(title->text().endsWith(" *"));
        QTRY_COMPARE(control<QLabel>(w, "gscriptValidationLabel")->text(), QString("Syntax OK"));
        QVERIFY(control<QWidget>(w, "gscriptLineNumbers")->isVisible());
        control<QPushButton>(w, "programFind")->click();
        auto* query = control<QLineEdit>(w, "programFindQuery");
        QVERIFY(query->isVisible());
        query->setText("Draft.B");
        QTest::keyClick(query, Qt::Key_Return);
        QCOMPARE(editor->textCursor().selectedText(), QString("Draft.B"));
        QTest::keyClick(query, Qt::Key_Escape);
        QVERIFY(!query->isVisible());
        const auto before = vars.getVarScoped(project, "Draft.B");
        QTest::mouseClick(editor->viewport(), Qt::LeftButton, Qt::NoModifier,
                          editor->cursorRect().center());
        QCoreApplication::processEvents();
        QCOMPARE(vars.getVarScoped(project, "Draft.B"), before);
        QVERIFY(!control<QCheckBox>(w, "cbEditGcodeLock")->isVisible());
        QVERIFY(!control<QComboBox>(w, "cbProgramSource")->isVisible());

        auto* newProgram = control<QPushButton>(w, "programNew");
        QVERIFY(newProgram->isVisible());
        const auto answerNewProgramPrompt = [&w](QMessageBox::StandardButton answer) {
            QTimer::singleShot(0, &w, [answer] {
                auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                if (dialog && dialog->button(answer))
                    dialog->button(answer)->click();
            });
        };
        answerNewProgramPrompt(QMessageBox::Cancel);
        QTest::mouseClick(newProgram, Qt::LeftButton);
        QCOMPARE(editor->toPlainText(), QString("#Draft.B = 17"));
        QVERIFY(title->text().endsWith(" *"));
        answerNewProgramPrompt(QMessageBox::Discard);
        QTest::mouseClick(newProgram, Qt::LeftButton);
        QVERIFY(editor->toPlainText().isEmpty());
        QCOMPARE(title->text(), QString("Untitled"));
        worker->setCurrentIndex(0);
        QCOMPARE(editor->toPlainText(), QString("#Draft.A = 23"));
    }
    teSoftwareLog = nullptr;
}

void CellSceneSmoke::removeOfflineDevicesFromProject()
{
    const QString project = QStringLiteral("removal-test");
    auto& vars = VariableManager::instance();
    vars.updateVarScoped(project, "Devices.Inventory", QStringList{"robot0"});
    QCOMPARE(CellScene::rememberCamera(project, "industrial:Fixture", "Fixture"), QString("camera0"));
    vars.updateVarScoped(project, "detect0.CameraSourceId", QStringLiteral("camera0"));
    QTextEdit logSink;
    teSoftwareLog = &logSink;
    {
        RobotWindow w(nullptr, project);
        w.resize(1300, 800);
        w.show();
        auto* list = control<QTabBar>(w, "devicePills");
        auto* source = control<QComboBox>(w, "detectorCamera");
        QTRY_COMPARE(list->count(), 2);
        QCOMPARE(source->currentData().toString(), QString("camera0"));
        const auto openMenu = [&](const QString& id) -> QAction* {
            for (int i = 0; i < list->count(); ++i) {
                if (list->tabData(i).toString() != id)
                    continue;
                list->setCurrentIndex(i);
                QTest::keyClick(list, Qt::Key_F10, Qt::ShiftModifier);
                for (auto* menu : list->findChildren<QMenu*>("deviceRowMenu"))
                    if (menu->isVisible())
                        return menu->findChild<QAction*>("removeProjectDevice");
            }
            return nullptr;
        };
        const auto answer = [&w](bool remove) {
            QTimer::singleShot(0, &w, [&w, remove] {
                auto* dialog = w.findChild<QMessageBox*>("confirmRemoveProjectDevice");
                if (!dialog)
                    return;
                if (remove)
                    control<QPushButton>(w, "confirmRemoveDeviceButton")->click();
                else
                    dialog->button(QMessageBox::Cancel)->click();
            });
        };
        auto* remove = openMenu("robot0");
        QVERIFY(remove && remove->isEnabled());
        QPointer<QMenu> menu = qobject_cast<QMenu*>(remove->parent());
        answer(false);
        remove->trigger();
        if (menu) menu->hide();
        QCOMPARE(list->count(), 2);

        QVERIFY(QMetaObject::invokeMethod(&w, "industrialSceneConnection", Q_ARG(bool, true),
                                          Q_ARG(QString, QString("Fixture"))));
        remove = openMenu("camera0");
        QVERIFY(remove && !remove->isEnabled());
        qobject_cast<QMenu*>(remove->parent())->hide();
        QVERIFY(QMetaObject::invokeMethod(&w, "industrialSceneConnection", Q_ARG(bool, false),
                                          Q_ARG(QString, QString("Fixture"))));
        remove = openMenu("camera0");
        QVERIFY(remove && remove->isEnabled());
        menu = qobject_cast<QMenu*>(remove->parent());
        answer(true);
        remove->trigger();
        if (menu) menu->hide();
        QCOMPARE(list->count(), 1);
        QCOMPARE(source->findData("camera0"), -1);
        QVERIFY(source->currentData().toString().isEmpty());

        remove = openMenu("robot0");
        QVERIFY(remove && remove->isEnabled());
        menu = qobject_cast<QMenu*>(remove->parent());
        answer(true);
        remove->trigger();
        if (menu) menu->hide();
        QCOMPARE(list->count(), 0);
        QCOMPARE(vars.getVarScoped(project, "Devices.RemovedSerial").toStringList(), QStringList{"robot0"});
        QVERIFY(vars.getVarScoped(project, "Devices.Inventory").toStringList().isEmpty());
    }
    {
        RobotWindow reopened(nullptr, project);
        QCOMPARE(control<QTabBar>(reopened, "devicePills")->count(), 0);
        QVERIFY(QMetaObject::invokeMethod(&reopened, "industrialSceneSources",
                                          Q_ARG(QStringList, QStringList{"Fixture"})));
        QCOMPARE(control<QTabBar>(reopened, "devicePills")->count(), 0);
    }
    teSoftwareLog = nullptr;
}

void CellSceneSmoke::trackingAndCalibration()
{
    const QString project = QStringLiteral("simulation");
    auto& vars = VariableManager::instance();
    vars.updateBatchScoped(project,
                           {{"Devices.Inventory", QStringList{"robot0", "conveyor0", "encoder0"}},
                            {"encoder0.EncoderType", 2},
                            {"detect0.CameraSourceId", QStringLiteral("media")}});

    QTextEdit logSink;
    teSoftwareLog = &logSink;
    RobotWindow w(nullptr, project);
    w.resize(1320, 840);
    w.show();
    auto* scene = control<CellScene>(w, "cellScene");
    auto* workspaces = control<QTabWidget>(w, "twModule");
    // Expose the hidden tool for the rest of this test only.
    workspaces->addTab(scene, QStringLiteral("Cell 3D"));
    workspaces->setCurrentWidget(scene);
    auto* canvas = control<QWidget>(w, "cellCanvas");
    auto* tracking = w.TrackingManagerInstance->Trackings.first();
    auto* encoder = control<QComboBox>(w, "cbEncoderType");
    encoder->setCurrentText("Virtual Encoder");
    QCOMPARE(encoder->currentText(), QString("Virtual Encoder"));
    auto provideSample = [&](float mm)
    {
        return QMetaObject::invokeMethod(
            tracking,
            [tracking, mm]
            {
                tracking->SetVirtualEncoderPosition(mm);
                tracking->GetVirtualEncoderPosition();
                tracking->PublishNow();
            },
            Qt::BlockingQueuedConnection);
    };
    QVERIFY(provideSample(0));
    scene->selectDevice("conveyor0");
    auto* yaw = control<QDoubleSpinBox>(w, "poseYaw");
    auto* apply = control<QPushButton>(w, "applyPose");
    apply->click();
    control<QGroupBox>(w, "gbCameraVariable")->setChecked(true);
    control<QComboBox>(w, "cbAutoUpdateObjectsDisplay")->setCurrentIndex(1);
    setField(w, "leAddObjectWidth", 14);
    setField(w, "leAddObjectHeight", 18);
    for (const auto& p : {QPointF(-50, 12), QPointF(0, -20), QPointF(70, 26)})
    {
        setField(w, "leAddObjectX", p.x());
        setField(w, "leAddObjectY", p.y());
        auto* add = control<QPushButton>(w, "pbAddObjectHere");
        QVERIFY(add->isEnabled());
        add->click();
    }
    QTRY_COMPARE_WITH_TIMEOUT(tracking->getTrackedObjectsCopy().size(), 3, 1500);
    const auto initial = tracking->getTrackedObjectsCopy();
    yaw->setValue(90); // The direction must remain +X while this is only a draft.
    QVERIFY(provideSample(25));
    const auto before = tracking->getTrackedObjectsCopy();
    apply->click();
    QCOMPARE(vars.getVarScoped(project, "conveyor0.Pose.Yaw").toDouble(), 90.);
    QVERIFY(provideSample(25)); // Apply with stationary encoder.
    const auto atApply = tracking->getTrackedObjectsCopy();
    QVERIFY(provideSample(50));
    const auto after = tracking->getTrackedObjectsCopy();
    QCOMPARE(after.size(), 3);
    const QString list = tracking->GetListName();
    for (int i = 0; i < 3; ++i)
    {
        QVERIFY((before[i].center - initial[i].center - QVector3D(25, 0, 0)).length() < .001f);
        QCOMPARE(atApply[i].center, before[i].center);
        QVERIFY((after[i].center - atApply[i].center - QVector3D(0, 25, 0)).length() < .001f);
        QCOMPARE(after[i].uid, initial[i].uid);
        QCOMPARE(after[i].angle, initial[i].angle);
        QCOMPARE(vars.getVarScoped(project, list + QString(".%1.Y").arg(i)).toFloat(),
                 after[i].center.y());
        qInfo() << "UID" << after[i].uid << "start" << initial[i].center << "before Apply"
                << before[i].center << "at Apply" << atApply[i].center
                << "after virtual encoder +25 mm" << after[i].center;
    }

    auto* source = control<QComboBox>(w, "detectorCamera");
    QCOMPARE(source->currentData().toString(), QString("media"));
    // Supply pixels via the camera; wait for the current Detector pipeline to
    // present the frame rather than observing the independent legacy node.
    QVERIFY(QMetaObject::invokeMethod(
        w.CameraInstance,
        [&w] { w.CameraInstance->SetImages({cv::Mat(240, 320, CV_8UC3, cv::Scalar(55, 55, 55))}); },
        Qt::BlockingQueuedConnection));
    control<QAbstractButton>(w, "pbCapture")->click();
    auto* viewer = control<ImageViewer>(w, "gvImageViewer");
    QTRY_VERIFY_WITH_TIMEOUT(viewer->GetImageSize().width() > 1 &&
                            viewer->GetImageSize().height() > 1, 2000);
    // Calibrate XY is the tool that publishes the calibrated coverage. Robot XY
    // is typed in, so no robot is read or moved.
    auto* calibrateButton = control<QPushButton>(w, "pbCalibrateImageMapping");
    const auto lineEdit = [&w](const QString& accessibleName)
    {
        for (auto* edit : w.findChildren<QLineEdit*>())
            if (edit->accessibleName() == accessibleName)
                return edit;
        qFatal("Missing Calibrate XY field: %s", qPrintable(accessibleName));
        return static_cast<QLineEdit*>(nullptr);
    };
    QSize calibrationSize;
    auto calibrateXY = [&](QPointF a, QPointF b)
    {
        QTRY_VERIFY_WITH_TIMEOUT(calibrateButton->isEnabled(), 2000);
        calibrateButton->click();
        control<QComboBox>(w, "detectorXYMethod")->setCurrentIndex(1); // 2-Point Similarity
        auto* image = control<HomographyImageView>(w, "homographyImage");
        QTRY_VERIFY_WITH_TIMEOUT(image->hasFrame(), 2000);
        calibrationSize = image->frameSize();
        const QPointF pixels[] = {{0, 0}, {100, 0}};
        const QPointF robot[] = {a, b};
        for (int i = 0; i < 2; ++i)
        {
            image->setReference(i, pixels[i]);
            emit image->referencePicked(i, pixels[i]);
            lineEdit(QStringLiteral("Reference %1 robot X in millimeters").arg(i + 1))
                ->setText(QString::number(robot[i].x()));
            lineEdit(QStringLiteral("Reference %1 robot Y in millimeters").arg(i + 1))
                ->setText(QString::number(robot[i].y()));
        }
        auto* applyMapping = control<QPushButton>(w, "detectorXYApplyMapping");
        QVERIFY(applyMapping->isEnabled());
        applyMapping->click();
        // Apply closes the editor; wait until its page is gone before reopening it.
        QTRY_VERIFY(!w.findChild<HomographyImageView*>(QStringLiteral("homographyImage")));
        workspaces->setCurrentWidget(scene);
    };
    calibrateXY({-100, 100}, {0, 100});
    if (QTest::currentTestFailed())
        return;
    QString footprintKey;
    const auto root = project + QStringLiteral(".Cell.Vision.");
    for (const auto& key : vars.keys(project, false))
        if (key.startsWith(root) && key.endsWith(QStringLiteral(".Points")))
            footprintKey = key;
    QVERIFY2(!footprintKey.isEmpty(),
             "Calibrate XY did not publish a footprint from the processed image");
    const QPolygonF first = vars.getVar(footprintKey).value<QPolygonF>();
    QCOMPARE(first.size(), 4);
    QCOMPARE(first[0], QPointF(-100, 100));
    const auto beforeImage = canvas->grab().toImage();
    calibrateXY({-80, 110}, {-80, 160});
    if (QTest::currentTestFailed())
        return;
    const QPolygonF second = vars.getVar(footprintKey).value<QPolygonF>();
    const auto afterImage = canvas->grab().toImage();
    QCOMPARE(second.size(), 4);
    // Image +X maps to robot +Y at 0.5 mm per pixel. Flip image Y is on by
    // default, so image +Y maps to robot -X at the same scale.
    QVERIFY(QLineF(second[0], QPointF(-80, 110)).length() < .01);
    const QPointF topRight(-80, 110 + .5 * (calibrationSize.width() - 1));
    QVERIFY(QLineF(second[1], topRight).length() < .01);
    const QPointF bottomLeft(-80 - .5 * (calibrationSize.height() - 1), 110);
    QVERIFY(QLineF(second[3], bottomLeft).length() < .01);
    QVERIFY(beforeImage != afterImage);
    qInfo() << "Calibration image" << calibrationSize << "first footprint" << first
            << "updated footprint" << second;
    if (const auto out = qEnvironmentVariable("DELTA_X_SCENE_SMOKE_ARTIFACTS"); !out.isEmpty())
    {
        QVERIFY(beforeImage.save(QDir(out).filePath("coverage-before.png")));
        QVERIFY(afterImage.save(QDir(out).filePath("coverage-after.png")));
    }

    const auto timerStart = tracking->getTrackedObjectsCopy().first().center;
    setField(w, "leEncoderVelocity", 80);
    control<QPushButton>(w, "pbSetEncoderVelocity")->click();
    setField(w, "leEncoderInterval", 100);
    control<QPushButton>(w, "pbSetEncoderInterval")->click();
    QTRY_VERIFY(tracking->getTrackedObjectsCopy().first().center.y() >= timerStart.y() + 5);
    setField(w, "leEncoderInterval", 0);
    control<QPushButton>(w, "pbSetEncoderInterval")->click();
    const auto timerEnd = tracking->getTrackedObjectsCopy().first().center;
    QVERIFY(std::abs(timerEnd.x() - timerStart.x()) < .01);
    qInfo() << "Scheduled virtual encoder confirmed +Y" << timerStart << "->" << timerEnd;

    // Exercise the same callbacks that the GigE/USB3 plugin uses without
    // starting a vendor SDK or touching a physical camera.
    QVERIFY(QMetaObject::invokeMethod(&w, "industrialSceneSources",
                                      Q_ARG(QStringList, (QStringList{"Fixture A", "Fixture B"}))));
    const auto roster = vars.getVarScoped(project, "Devices.CameraSources").toStringList();
    QCOMPARE(roster.size(), 2);
    QVERIFY(source->findData("camera0") >= 0);
    QVERIFY(source->findData("camera1") >= 0);
    const auto frame = cv::Mat(240, 320, CV_8UC3, cv::Scalar(60, 60, 60));
    connect(
        w.CameraInstance, &Camera::RequestCapture, w.CameraInstance,
        [camera = w.CameraInstance, frame] { camera->GetImageFromExternal(frame); },
        Qt::DirectConnection);
    auto online = [&](bool state, QString name)
    {
        return QMetaObject::invokeMethod(&w, "industrialSceneConnection", Q_ARG(bool, state),
                                         Q_ARG(QString, name));
    };
    source->setCurrentIndex(source->findData("camera0"));
    auto* capture = control<QAbstractButton>(w, "pbCapture");
    QVERIFY(!capture->isEnabled());
    QVERIFY(online(true, "Fixture A"));
    QVERIFY(capture->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(viewer->GetImageSize().width() > 1, 5000);
    calibrateXY({-100, 100}, {0, 100});
    if (QTest::currentTestFailed())
        return;
    const auto a =
        vars.getVarScoped(project, "Cell.Vision.detect0.camera0.Points").value<QPolygonF>();
    QCOMPARE(a.size(), 4);
    source->setCurrentIndex(source->findData("camera1"));
    QVERIFY(!capture->isEnabled());
    QVERIFY(vars.getVarScoped(project, "camera0.Connected").toBool());
    QVERIFY(control<QLabel>(w, "calibrationCamera")->text().contains("Fixture B"));
    QVERIFY(!vars.containsFullKeyScoped(project, "Cell.Vision.detect0.camera1.Mapping"));
    QVERIFY(online(true, "Fixture B"));
    QTRY_VERIFY_WITH_TIMEOUT(viewer->GetImageSize().width() > 1, 5000);
    calibrateXY({-80, 110}, {-80, 160});
    if (QTest::currentTestFailed())
        return;
    const auto b =
        vars.getVarScoped(project, "Cell.Vision.detect0.camera1.Points").value<QPolygonF>();
    QCOMPARE(b.size(), 4);
    QVERIFY(a != b);
    QCOMPARE(vars.getVarScoped(project, "Cell.Vision.detect0.camera0.Points").value<QPolygonF>(),
             a);
    source->setCurrentIndex(source->findData("camera0"));
    QVERIFY(!capture->isEnabled()); // A is offline; its calibration remains available in 3D.
    QVERIFY(vars.getVarScoped(project, "camera1.Connected").toBool());
    QVERIFY(control<QLabel>(w, "calibrationCamera")->text().contains("Fixture A"));
    QCOMPARE(vars.getVarScoped(project, "detect0.CameraSourceId").toString(), QString("camera0"));
    qInfo() << "Camera routing kept independent device states and calibration for" << roster;
}

int main(int argc, char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir config;
    if (!config.isValid())
        return 2;
    QCoreApplication::setOrganizationName(QStringLiteral("DeltaXSceneSmoke"));
    QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, config.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, config.path());
    QApplication app(argc, argv);
    UiTheme::apply(app, QStringLiteral("Dark"));
    CellSceneSmoke test;
    return QTest::qExec(&test, argc, argv);
}

#include "CellSceneSmoke.moc"
