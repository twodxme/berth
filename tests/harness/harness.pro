QT += core gui network qml quick quickcontrols2 dbus testlib svg concurrent
CONFIG += c++17 release
TARGET = harness
TEMPLATE = app
SRC = $$PWD/../../src
INCLUDEPATH += $$SRC
HEADERS += $$SRC/actionlibrary.h $$SRC/animationimport.h $$SRC/appcatalog.h $$SRC/apprules.h $$SRC/deckmodel.h $$SRC/driver.h $$SRC/iconcatalog.h $$SRC/imageimport.h $$SRC/keyclipboard.h \
           $$SRC/liveview.h $$SRC/padfilewatcher.h $$SRC/padinfo.h $$SRC/padsettings.h $$SRC/setlist.h $$SRC/setfilestamp.h $$SRC/imagekeeper.h $$SRC/filepicker.h $$SRC/status.h $$SRC/theme.h $$SRC/translator.h \
           $$SRC/wiring.h
SOURCES += harness.cpp $$SRC/actionlibrary.cpp $$SRC/animationimport.cpp $$SRC/appcatalog.cpp $$SRC/apprules.cpp $$SRC/deckmodel.cpp $$SRC/driver.cpp $$SRC/iconcatalog.cpp \
           $$SRC/imageimport.cpp $$SRC/keyclipboard.cpp $$SRC/liveview.cpp $$SRC/padfilewatcher.cpp $$SRC/padinfo.cpp $$SRC/padsettings.cpp $$SRC/setlist.cpp $$SRC/setfilestamp.cpp $$SRC/imagekeeper.cpp $$SRC/padlayout.cpp $$SRC/status.cpp \
           $$SRC/theme.cpp $$SRC/translator.cpp
RESOURCES += $$SRC/resources.qrc
DEFINES += HARNESS_DIR=\\\"$$PWD\\\"
include(../../version.pri)
