QT       += core
QT       -= gui

TARGET = leandoc
CONFIG   += console
CONFIG   -= app_bundle

TEMPLATE = app

include(leandoc.pri)

HEADERS += \
    LeanDocTypstGen.h

SOURCES += \
    LeanDoc2Typst.cpp \
    LeanDocTypstGen.cpp
