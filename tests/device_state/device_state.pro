QT += core gui widgets network serialport testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_device_state

INCLUDEPATH += \
    $$PWD/../../include \
    $$PWD/../../include/device

SOURCES += \
    $$PWD/tst_device_state.cpp \
    $$PWD/../variable_manager/UnityTool_stub.cpp \
    $$PWD/../../src/VariableManager.cpp \
    $$PWD/../../src/DeltaX2MotionModel.cpp \
    $$PWD/../../src/device/DeviceManager.cpp \
    $$PWD/../../src/device/robot.cpp \
    $$PWD/../../src/device/slider.cpp \
    $$PWD/../../src/device/SerialIdentityScan.cpp \
    $$PWD/../../src/device/device.cpp \
    $$PWD/../../src/device/encoder.cpp \
    $$PWD/../../src/device/conveyor.cpp

HEADERS += \
    $$PWD/../../include/VariableManager.h \
    $$PWD/../../include/device/DeviceManager.h \
    $$PWD/../../include/device/robot.h \
    $$PWD/../../include/device/slider.h \
    $$PWD/../../include/device/device.h \
    $$PWD/../../include/device/encoder.h \
    $$PWD/../../include/device/conveyor.h

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
