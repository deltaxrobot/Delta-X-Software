QT += core gui widgets network testlib concurrent
macx: QT += multimedia
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_vision_pipeline

INCLUDEPATH += \
    $$PWD/../../include \
    $$PWD/../../include/device

DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)

SOURCES += \
    $$PWD/tst_vision_pipeline.cpp \
    $$PWD/../tracking_claim/UnityTool_stub.cpp \
    $$PWD/../../src/CameraCalibration.cpp \
    $$PWD/../../src/ConveyorCaptureSelector.cpp \
    $$PWD/../../src/ColorMask.cpp \
    $$PWD/../../src/DetectorTools.cpp \
    $$PWD/../../src/CalibrationMath.cpp \
    $$PWD/../../src/device/camera.cpp \
    $$PWD/../../src/UsbCameraDiscovery.cpp \
    $$PWD/../../src/ImagePipelineController.cpp \
    $$PWD/../../src/ImageProcessing.cpp \
    $$PWD/../../src/ImageRectification.cpp \
    $$PWD/../../src/PhoneCameraServer.cpp \
    $$PWD/../../src/SocketConnectionManager.cpp \
    $$PWD/../../src/CameraMotionEstimator.cpp \
    $$PWD/../../src/EncoderPickProbe.cpp \
    $$PWD/../../src/TrackingManager.cpp \
    $$PWD/../../src/VariableManager.cpp \
    $$PWD/../../src/TaskNode.cpp

HEADERS += \
    $$PWD/../../include/CalibrationMath.h \
    $$PWD/../../include/device/camera.h \
    $$PWD/../../include/ImagePipelineController.h \
    $$PWD/../../include/ImageProcessing.h \
    $$PWD/../../include/PhoneCameraServer.h \
    $$PWD/../../include/SocketConnectionManager.h \
    $$PWD/../../include/TrackingManager.h \
    $$PWD/../../include/VariableManager.h \
    $$PWD/../../include/TaskNode.h \
    $$PWD/../../include/VisionTypes.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}
win32:LIBS += strmiids.lib mfuuid.lib ole32.lib oleaut32.lib

include($$PWD/../common/test_isolation.pri)
