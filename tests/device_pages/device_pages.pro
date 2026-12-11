QT += core gui widgets testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_device_pages

INCLUDEPATH += $$PWD/../../include

SOURCES += \
    $$PWD/tst_device_pages.cpp \
    $$PWD/../../src/SliderPage.cpp \
    $$PWD/../../src/ExternalDevicePage.cpp \
    $$PWD/../../src/EncoderPage.cpp \
    $$PWD/../../src/ConveyorPage.cpp \
    $$PWD/../../src/RobotPage.cpp

HEADERS += \
    $$PWD/../../include/ConfirmedToggleButton.h \
    $$PWD/../../include/ElidedLabel.h \
    $$PWD/../../include/SliderPage.h \
    $$PWD/../../include/ExternalDevicePage.h \
    $$PWD/../../include/EncoderPage.h \
    $$PWD/../../include/ConveyorPage.h \
    $$PWD/../../include/RobotPage.h \
    $$PWD/../../include/Parameter.h

FORMS += \
    $$PWD/../../ui/SliderPage.ui \
    $$PWD/../../ui/ExternalDevicePage.ui \
    $$PWD/../../ui/EncoderPage.ui \
    $$PWD/../../ui/ConveyorPage.ui \
    $$PWD/../../ui/RobotPage.ui

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}

include($$PWD/../common/test_isolation.pri)
