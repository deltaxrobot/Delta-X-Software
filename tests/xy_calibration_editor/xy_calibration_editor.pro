QT += core gui widgets testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_xy_calibration_editor

INCLUDEPATH += $$PWD/../../include

DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)

SOURCES += \
    $$PWD/tst_xy_calibration_editor.cpp \
    $$PWD/../../src/CalibrationMath.cpp \
    $$PWD/../../src/HomographyImageView.cpp \
    $$PWD/../../src/UiTheme.cpp \
    $$PWD/../../src/VariableManager.cpp \
    $$PWD/../../src/XYCalibrationEditor.cpp \
    $$PWD/../tracking_claim/UnityTool_stub.cpp

HEADERS += \
    $$PWD/../../include/HomographyImageView.h \
    $$PWD/../../include/UiTheme.h \
    $$PWD/../../include/VariableManager.h \
    $$PWD/../../include/XYCalibrationEditor.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
