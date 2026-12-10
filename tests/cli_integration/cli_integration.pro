# Exercise the actual application composition without opening hardware devices.
include(../../DeltaRobotSoftware.pro)
QT += testlib
CONFIG += console testcase
CONFIG -= app_bundle
TARGET = tst_cli_integration
RC_ICONS =
SOURCES -= $$clean_path($$PWD/../../src/main.cpp)
INCLUDEPATH += $$PWD/../../cli
SOURCES += $$PWD/tst_cli_integration.cpp $$PWD/../../cli/McpStdio.cpp

include($$PWD/../common/test_isolation.pri)
