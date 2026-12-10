QT += core testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_external_vision_process

INCLUDEPATH += \
    $$PWD/../../include

SOURCES += \
    $$PWD/tst_external_vision_process.cpp \
    $$PWD/../../src/ExternalVisionProcess.cpp

HEADERS += \
    $$PWD/../../include/ExternalVisionProcess.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
