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
    $$PWD/../../src/EncoderPage.cpp

HEADERS += \
    $$PWD/../../include/ElidedLabel.h \
    $$PWD/../../include/SliderPage.h \
    $$PWD/../../include/ExternalDevicePage.h \
    $$PWD/../../include/EncoderPage.h

FORMS += \
    $$PWD/../../ui/SliderPage.ui \
    $$PWD/../../ui/ExternalDevicePage.ui \
    $$PWD/../../ui/EncoderPage.ui

win32:msvc* {
    QMAKE_CXXFLAGS += /std:c++17 /Zc:__cplusplus
}
