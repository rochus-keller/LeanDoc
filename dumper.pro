QT       += core
QT       -= gui

TARGET = dumper
CONFIG   += console
CONFIG   -= app_bundle

TEMPLATE = app

include(leandoc.pri)

SOURCES += \
    dumper.cpp
