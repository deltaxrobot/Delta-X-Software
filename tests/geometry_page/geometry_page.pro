QT += core gui widgets testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_geometry_page

INCLUDEPATH += $$PWD/../../include

SOURCES += \
    $$PWD/tst_geometry_page.cpp \
    $$PWD/../../src/GeometryPage.cpp

HEADERS += \
    $$PWD/../../include/GeometryPage.h

FORMS += \
    $$PWD/../../ui/GeometryPage.ui

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
