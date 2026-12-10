QT += core testlib
QT -= gui
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_gscript_formatter

INCLUDEPATH += $$PWD/../.. $$PWD/../../include $$PWD/../../sdk

SOURCES += \
    $$PWD/tst_gscript_formatter.cpp \
    $$PWD/../../src/GScriptFormatter.cpp \
    $$PWD/../../src/GScriptAnalyzer.cpp \
    $$PWD/../../src/PluginExtensionRegistry.cpp

HEADERS += \
    $$PWD/../../include/GScriptFormatter.h \
    $$PWD/../../include/GScriptAnalyzer.h \
    $$PWD/../../include/GScriptSyntax.h \
    $$PWD/../../include/PluginExtensionRegistry.h \
    $$PWD/../../sdk/DeltaXDeviceProvider.h \
    $$PWD/../../sdk/DeltaXGScriptProvider.h \
    $$PWD/../../sdk/DeltaXServiceProvider.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
