include($$PWD/../../config/warnings.pri)
QT += core gui widgets testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TARGET = tst_automation_setup
INCLUDEPATH += $$PWD/../.. $$PWD/../../include $$PWD/../../sdk
SOURCES += tst_automation_setup.cpp ../../src/AutomationRecipe.cpp ../../src/GScriptAnalyzer.cpp ../../src/PluginExtensionRegistry.cpp
HEADERS += ../../include/AutomationRecipe.h ../../include/GScriptAnalyzer.h ../../include/PluginExtensionRegistry.h

SOURCES += ../../src/AutomationSetupDialog.cpp
HEADERS += ../../include/AutomationSetupDialog.h

SOURCES += $$PWD/../../src/AutomationCalibration.cpp
HEADERS += $$PWD/../../include/AutomationCalibration.h

DELTA_X_ROOT = $$clean_path($$PWD/../..)
include($$DELTA_X_ROOT/config/opencv.pri)

SOURCES += $$PWD/../../src/AutomationCalibrationPanel.cpp
HEADERS += $$PWD/../../include/AutomationCalibrationPanel.h

HEADERS += $$PWD/../automation_setup/CalibrationFixtures.h

SOURCES += ../../src/VariableManager.cpp ../variable_manager/UnityTool_stub.cpp
HEADERS += ../../include/VariableManager.h

SOURCES += $$PWD/../../src/AutomationWorkflow.cpp
HEADERS += $$PWD/../../include/AutomationWorkflow.h
SOURCES += $$PWD/../../src/AutomationWorkflowDialog.cpp
HEADERS += $$PWD/../../include/AutomationWorkflowDialog.h
