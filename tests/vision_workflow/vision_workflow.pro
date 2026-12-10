QT += core testlib
QT -= gui
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_vision_workflow

INCLUDEPATH += \
    $$PWD/../../include

SOURCES += \
    $$PWD/tst_vision_workflow.cpp \
    $$PWD/../../src/VisionWorkflow.cpp

HEADERS += \
    $$PWD/../../include/VisionWorkflow.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
