QT += core gui widgets testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_plugin_host_bridge

INCLUDEPATH += \
    $$PWD/../../include

SOURCES += \
    $$PWD/tst_plugin_host_bridge.cpp \
    $$PWD/activity_stub.cpp \
    $$PWD/../../src/CameraMotionEstimator.cpp \
    $$PWD/../../src/CellSupervisor.cpp \
    $$PWD/../../src/DeviceCommandBroker.cpp \
    $$PWD/../../src/EncoderPickProbe.cpp \
    $$PWD/../../src/PluginHostBridge.cpp \
    $$PWD/../../src/TrackingManager.cpp \
    $$PWD/../../src/VariableManager.cpp

HEADERS += \
    $$PWD/../../include/CellSupervisor.h \
    $$PWD/../../include/DeviceCommandBroker.h \
    $$PWD/../../include/PluginHostBridge.h \
    $$PWD/../../include/TrackingManager.h \
    $$PWD/../../include/VariableManager.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus /permissive-
}

include($$PWD/../common/test_isolation.pri)
