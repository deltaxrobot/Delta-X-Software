QT += core gui widgets testlib concurrent
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_detector_tools_dialog

INCLUDEPATH += $$PWD/../../include

DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)

SOURCES += \
    $$PWD/tst_detector_tools_dialog.cpp \
    $$PWD/../../src/ColorMask.cpp \
    $$PWD/../../src/ColorSampleView.cpp \
    $$PWD/../../src/DetectorTools.cpp \
    $$PWD/../../src/DetectorToolsDialog.cpp \
    $$PWD/../../src/UiTheme.cpp

HEADERS += \
    $$PWD/../../include/ColorSampleView.h \
    $$PWD/../../include/DetectorToolsDialog.h \
    $$PWD/../../include/UiTheme.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
