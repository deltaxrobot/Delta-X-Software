QT += core gui widgets multimedia network concurrent testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_ui_theme
INCLUDEPATH += $$PWD/form_widgets $$PWD/../../include
DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)
QT += svg
greaterThan(QT_MAJOR_VERSION, 5): QT += svgwidgets
win32:LIBS += strmiids.lib mfuuid.lib ole32.lib oleaut32.lib
SOURCES += $$PWD/../../src/DrawingProgram.cpp \
    $$PWD/../../src/DrawingVectorImporter.cpp \
    $$PWD/../../src/DrawingWidget.cpp \
    $$PWD/../../src/DrawingExporter.cpp \
    $$PWD/../../src/DrawingPage.cpp \
    $$PWD/../../src/SliderPage.cpp \
    $$PWD/../../src/ExternalDevicePage.cpp \
    $$PWD/../../src/GeometryPage.cpp \
    $$PWD/../../src/HomographyImageView.cpp \
    $$PWD/../../src/ColorSampleView.cpp \
    $$PWD/../../src/ColorMask.cpp \
    $$PWD/../../src/FilterWindow.cpp \
    $$PWD/../../src/FilterWork.cpp \
    $$PWD/../../src/VariableManager.cpp \
    $$PWD/../tracking_claim/UnityTool_stub.cpp \
    $$PWD/../../src/TwoPointCalibrationDialog.cpp \
    $$PWD/../../src/CalibrationMath.cpp \
    $$PWD/../../src/CameraSelectionDialog.cpp \
    $$PWD/../../src/UsbCameraDiscovery.cpp \
    $$PWD/../../src/PhoneCameraDialog.cpp \
    $$PWD/../../src/PhoneCameraServer.cpp
HEADERS += $$PWD/../../include/DrawingWidget.h \
    $$PWD/../../include/DrawingVectorImporter.h \
    $$PWD/../../include/DrawingExporter.h \
    $$PWD/../../include/DrawingPage.h \
    $$PWD/../../include/SliderPage.h \
    $$PWD/../../include/ExternalDevicePage.h \
    $$PWD/../../include/GeometryPage.h \
    $$PWD/../../include/HomographyImageView.h \
    $$PWD/../../include/ColorSampleView.h \
    $$PWD/../../include/FilterWindow.h \
    $$PWD/../../include/FilterWork.h \
    $$PWD/../../include/VariableManager.h \
    $$PWD/../../include/TwoPointCalibrationDialog.h \
    $$PWD/../../include/CameraSelectionDialog.h \
    $$PWD/../../include/PhoneCameraDialog.h \
    $$PWD/../../include/PhoneCameraServer.h
SOURCES += $$PWD/tst_ui_theme.cpp \
    $$PWD/../../src/ProjectSocketStatus.cpp \
    $$PWD/../../src/ProjectSettingsDialog.cpp \
    $$PWD/../../src/ProgrammingReference.cpp \
    $$PWD/../../src/FrameTransformEditor.cpp \
    $$PWD/../../src/codeeditor.cpp \
    $$PWD/../../src/GScriptVariableInspector.cpp \
    $$PWD/../../src/DevicePillBar.cpp \
    $$PWD/../../src/ProgramStartPage.cpp \
    $$PWD/../../src/UiTheme.cpp \
    $$PWD/../../src/RobotJogControls.cpp \
    $$PWD/../../src/RobotPanelLayout.cpp \
    $$PWD/../../src/GcodeHighlighter.cpp \
    $$PWD/../../src/SettingsPanel.cpp \
    $$PWD/../../src/SettingsManager.cpp \
    $$PWD/../../src/ModernDialog.cpp
HEADERS += $$PWD/../../include/UiTheme.h \
    $$PWD/../../include/ProjectSocketStatus.h \
    $$PWD/../../include/FrameTransformEditor.h \
    $$PWD/../../include/codeeditor.h \
    $$PWD/../../include/GScriptVariableInspector.h \
    $$PWD/../../include/ProgramStartPage.h \
    $$PWD/../../include/RobotPanelLayout.h \
    $$PWD/../../include/GcodeHighlighter.h \
    $$PWD/../../include/SettingsPanel.h \
    $$PWD/../../include/SettingsManager.h \
    $$PWD/../../include/ModernDialog.h
FORMS += $$PWD/../../ui/RobotWindow.ui $$PWD/../../ui/MainWindow.ui \
    $$PWD/../../ui/FilterWindow.ui $$PWD/../../ui/SliderPage.ui \
    $$PWD/../../ui/ExternalDevicePage.ui $$PWD/../../ui/GeometryPage.ui \
    $$PWD/../../ui/VisionPage.ui $$PWD/../../ui/ProgramCodePage.ui \
    $$PWD/../../ui/EncoderPage.ui $$PWD/../../ui/ConveyorPage.ui $$PWD/../../ui/RobotPage.ui
RESOURCES += $$PWD/../../resource.qrc

include($$PWD/../common/test_isolation.pri)
