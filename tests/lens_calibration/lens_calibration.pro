QT += core gui widgets testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_lens_calibration

INCLUDEPATH += \
    $$PWD/../../include

DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)

SOURCES += \
    $$PWD/tst_lens_calibration.cpp \
    $$PWD/../variable_manager/UnityTool_stub.cpp \
    $$PWD/../../src/CameraCalibration.cpp \
    $$PWD/../../src/LensCalibrationDialog.cpp \
    $$PWD/../../src/LensCalibrationSampler.cpp \
    $$PWD/../../src/UiTheme.cpp \
    $$PWD/../../src/VariableManager.cpp

HEADERS += \
    $$PWD/../../include/CameraCalibration.h \
    $$PWD/../../include/LensCalibrationDialog.h \
    $$PWD/../../include/LensCalibrationSampler.h \
    $$PWD/../../include/UiTheme.h \
    $$PWD/../../include/VariableManager.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
