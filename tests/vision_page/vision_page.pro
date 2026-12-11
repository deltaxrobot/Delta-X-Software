QT += core gui widgets printsupport testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_vision_page

INCLUDEPATH += $$PWD/../../include

DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)

SOURCES += \
    $$PWD/tst_vision_page.cpp \
    $$PWD/../tracking_claim/UnityTool_stub.cpp \
    $$PWD/../../src/VisionPage.cpp \
    $$PWD/../../src/ImageViewer.cpp \
    $$PWD/../../src/PointTool.cpp \
    $$PWD/../../src/VariableManager.cpp

HEADERS += \
    $$PWD/../../include/VisionPage.h \
    $$PWD/../../include/ImageViewer.h \
    $$PWD/../../include/PointTool.h \
    $$PWD/../../include/VariableManager.h

FORMS += \
    $$PWD/../../ui/VisionPage.ui

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
