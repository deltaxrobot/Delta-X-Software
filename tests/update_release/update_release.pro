QT += core testlib
QT -= gui
CONFIG += testcase console c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_update_release
INCLUDEPATH += $$PWD/../../include
SOURCES += $$PWD/tst_update_release.cpp $$PWD/../../src/UpdateRelease.cpp
HEADERS += $$PWD/../../include/UpdateRelease.h

include($$PWD/../common/test_isolation.pri)
