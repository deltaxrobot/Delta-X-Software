include($$PWD/../../config/warnings.pri)
QT += core gui widgets testlib network serialport printsupport multimedia svg concurrent
greaterThan(QT_MAJOR_VERSION, 5): QT += svgwidgets
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_gscript_runtime

INCLUDEPATH += \
    $$PWD/../.. \
    $$PWD/../../include \
    $$PWD/../../include/device \
    $$PWD/../../sdk

DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)

SOURCES += \
    $$PWD/tst_gscript_runtime.cpp \
    $$PWD/SoftwareManager_stub.cpp \
    $$PWD/../../src/UnityTool.cpp \
    $$PWD/../../src/GcodeScript.cpp \
    $$files($$PWD/../../src/GScriptRuntime*.cpp) \
    $$PWD/../../src/GScriptProgram.cpp \
    $$PWD/../../src/GScriptAnalyzer.cpp \
    $$PWD/../../src/PluginExtensionRegistry.cpp \
    $$PWD/../../src/CloudPointMapper.cpp \
    $$PWD/../../src/VariableManager.cpp

HEADERS += \
    $$PWD/../../include/GcodeScript.h \
    $$PWD/../../include/GScriptAnalyzer.h \
    $$PWD/../../include/PluginExtensionRegistry.h \
    $$PWD/../../include/CloudPointMapper.h \
    $$PWD/../../include/VariableManager.h

FORMS += $$PWD/../../ui/GcodeReference.ui

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus /permissive- /bigobj /FS
}

SOURCES += $$PWD/../../src/VisionScriptBridge.cpp
HEADERS += $$PWD/../../include/VisionScriptBridge.h

SOURCES += $$PWD/../../src/GScriptEditorSupport.cpp
HEADERS += $$PWD/../../include/GScriptEditorSupport.h

SOURCES += $$PWD/../../src/AutomationRecipe.cpp
HEADERS += $$PWD/../../include/AutomationRecipe.h

SOURCES += $$PWD/../../src/AutomationCalibration.cpp
HEADERS += $$PWD/../../include/AutomationCalibration.h

HEADERS += $$PWD/../automation_setup/CalibrationFixtures.h

SOURCES += $$PWD/../../src/CellRecovery.cpp
HEADERS += $$PWD/../../include/CellRecovery.h

SOURCES += $$PWD/../../src/GScriptCloudPointService.cpp

SOURCES += $$PWD/../../src/AutomationWorkflow.cpp
HEADERS += $$PWD/../../include/AutomationWorkflow.h

SOURCES += $$PWD/../../src/FirmwareMotion.cpp
