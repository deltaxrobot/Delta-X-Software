include($$PWD/../../config/warnings.pri)
QT += core testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_cell_recovery
INCLUDEPATH += $$PWD/../../include
SOURCES += $$PWD/tst_cell_recovery.cpp $$PWD/../../src/CellRecovery.cpp
HEADERS += $$PWD/../../include/CellRecovery.h
