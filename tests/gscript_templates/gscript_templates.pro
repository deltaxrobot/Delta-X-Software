QT += core gui widgets testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_gscript_templates

INCLUDEPATH += $$PWD/../.. $$PWD/../../include $$PWD/../../sdk

SOURCES += \
    $$PWD/tst_gscript_templates.cpp \
    $$PWD/../../src/GScriptAnalyzer.cpp \
    $$PWD/../../src/GScriptEditorSupport.cpp \
    $$PWD/../../src/GScriptTemplateDialog.cpp \
    $$PWD/../../src/PluginExtensionRegistry.cpp

HEADERS += \
    $$PWD/../../include/GScriptAnalyzer.h \
    $$PWD/../../include/GScriptEditorSupport.h \
    $$PWD/../../include/GScriptTemplateDialog.h \
    $$PWD/../../include/PluginExtensionRegistry.h

# Only the tabletop example, at the path the application bundles it under.
RESOURCES += $$PWD/gscript_templates.qrc

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
