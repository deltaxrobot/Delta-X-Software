QT += core testlib
QT -= gui
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_gscript_expression

INCLUDEPATH += $$PWD/../../include

SOURCES += \
    $$PWD/tst_gscript_expression.cpp \
    $$PWD/../../src/GScriptExpression.cpp

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
