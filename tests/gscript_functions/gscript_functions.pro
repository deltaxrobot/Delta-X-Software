QT += core gui widgets testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_gscript_functions

INCLUDEPATH += $$PWD/../../include

DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)

SOURCES += \
    $$PWD/tst_gscript_functions.cpp \
    $$PWD/../tracking_claim/UnityTool_stub.cpp \
    $$PWD/../../src/CloudPointMapper.cpp \
    $$PWD/../../src/GScriptCloudPoint.cpp \
    $$PWD/../../src/GScriptFunctions.cpp \
    $$PWD/../../src/VariableManager.cpp

HEADERS += \
    $$PWD/../../include/CloudPointMapper.h \
    $$PWD/../../include/GScriptCloudPoint.h \
    $$PWD/../../include/GScriptFunctions.h \
    $$PWD/../../include/VariableManager.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
