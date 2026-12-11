QT += core testlib
QT -= gui
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_motion_time

INCLUDEPATH += $$PWD/../../include

SOURCES += \
    $$PWD/tst_motion_time.cpp \
    $$PWD/../../src/DeltaX2MotionModel.cpp

HEADERS += \
    $$PWD/../../include/DeltaX2MotionModel.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
