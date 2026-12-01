include($$PWD/../../config/warnings.pri)
QT += core gui widgets network testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_orange_pi_camera
INCLUDEPATH += $$PWD/../../include $$PWD/../../include/device
DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)
SOURCES += $$PWD/tst_orange_pi_camera.cpp \
    $$PWD/../../src/OrangePiCameraClient.cpp \
    $$PWD/../../src/device/camera.cpp \
    $$PWD/../../src/PhoneCameraServer.cpp
HEADERS += $$PWD/../../include/OrangePiCameraClient.h \
    $$PWD/../../include/device/camera.h \
    $$PWD/../../include/PhoneCameraServer.h

SOURCES += $$PWD/../../src/CameraCaptureProcess.cpp
HEADERS += $$PWD/../../include/CameraCaptureProcess.h

QT += multimedia
