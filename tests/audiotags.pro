TEMPLATE = app
TARGET = audiotags-test
QT = core
CONFIG += console c++11
CONFIG -= app_bundle
SOURCES += audiotags_harness.cpp ../src/util/audiotags.cpp
HEADERS += ../src/util/audiotags.h
