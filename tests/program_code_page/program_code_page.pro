QT += core gui widgets testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_program_code_page

INCLUDEPATH += $$PWD/../../include

SOURCES += \
    $$PWD/tst_program_code_page.cpp \
    $$PWD/../../src/ProgramCodePage.cpp \
    $$PWD/../../src/codeeditor.cpp

HEADERS += \
    $$PWD/../../include/ProgramCodePage.h \
    $$PWD/../../include/codeeditor.h

FORMS += \
    $$PWD/../../ui/ProgramCodePage.ui

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
