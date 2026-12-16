TEMPLATE = app
TARGET = hlssegments-test
QT = core
CONFIG += console c++11
CONFIG -= app_bundle
SOURCES += hlssegments_harness.cpp ../src/util/hlssegments.cpp
HEADERS += ../src/util/hlssegments.h
