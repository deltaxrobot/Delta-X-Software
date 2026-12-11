QT += core gui widgets network testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_phone_control_dialog

INCLUDEPATH += \
    $$PWD/../../include

DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)

SOURCES += \
    $$PWD/tst_phone_control_dialog.cpp \
    $$PWD/../tracking_claim/UnityTool_stub.cpp \
    $$PWD/../../src/PhoneControlDialog.cpp \
    $$PWD/../../src/SocketConnectionManager.cpp \
    $$PWD/../../src/UiTheme.cpp \
    $$PWD/../../src/VariableManager.cpp

HEADERS += \
    $$PWD/../../include/PhoneControlDialog.h \
    $$PWD/../../include/SocketConnectionManager.h \
    $$PWD/../../include/UiTheme.h \
    $$PWD/../../include/VariableManager.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
