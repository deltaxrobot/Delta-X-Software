include($$PWD/../../config/warnings.pri)
QT += core gui widgets network testlib concurrent
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_multi_camera_vision
SOURCES += $$PWD/../../src/CellSimulation.cpp $$PWD/../../src/WorkcellScene.cpp
HEADERS += $$PWD/../../include/CellSimulation.h
INCLUDEPATH += $$PWD/../../include
DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)
SOURCES += $$PWD/tst_multi_camera_vision.cpp \
    $$PWD/../../src/MultiCameraVision.cpp \
    $$PWD/../../src/VisionCameraSession.cpp \
    $$PWD/../../src/MultiCameraVisionWorkspace.cpp \
    $$PWD/../../src/OrangePiCameraClient.cpp \
    $$PWD/../../src/UiTheme.cpp \
    $$PWD/../../src/VariableManager.cpp \
    $$PWD/../variable_manager/UnityTool_stub.cpp
HEADERS += $$PWD/../../include/MultiCameraVision.h \
    $$PWD/../../include/VisionCameraSession.h \
    $$PWD/../../include/MultiCameraVisionWorkspace.h \
    $$PWD/../../include/OrangePiCameraClient.h \
    $$PWD/../../include/VariableManager.h

RESOURCES += $$PWD/../../resource.qrc

SOURCES += $$PWD/../../src/VisionGeometry.cpp $$PWD/../../src/CameraSetupPanel.cpp $$PWD/../../src/CameraCalibration.cpp
HEADERS += $$PWD/../../include/CameraSetupPanel.h

SOURCES += $$PWD/../../src/VisionRecipe.cpp

SOURCES += $$PWD/../../src/VisionObjectTracker.cpp

SOURCES += $$PWD/../../src/VisionScriptBridge.cpp
HEADERS += $$PWD/../../include/VisionScriptBridge.h

SOURCES += $$PWD/../../src/CameraCaptureProcess.cpp
HEADERS += $$PWD/../../include/CameraCaptureProcess.h

SOURCES += $$PWD/../../src/ExternalDetector.cpp
HEADERS += $$PWD/../../include/ExternalDetector.h

QT += multimedia
SOURCES += $$PWD/../../src/FirmwareMotion.cpp
