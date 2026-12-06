QT += core gui qml quick quickcontrols2 dbus testlib svg concurrent
CONFIG += c++17 release
TARGET = harness
TEMPLATE = app
SRC = $$PWD/../../src
INCLUDEPATH += $$SRC
HEADERS += $$SRC/actionlibrary.h $$SRC/appcatalog.h $$SRC/apprules.h $$SRC/deckmodel.h $$SRC/driver.h $$SRC/iconcatalog.h $$SRC/imageimport.h \
           $$SRC/liveview.h $$SRC/padfilewatcher.h $$SRC/padinfo.h $$SRC/padsettings.h $$SRC/setlist.h $$SRC/filepicker.h $$SRC/status.h $$SRC/theme.h $$SRC/translator.h \
           $$SRC/wiring.h
SOURCES += harness.cpp $$SRC/actionlibrary.cpp $$SRC/appcatalog.cpp $$SRC/apprules.cpp $$SRC/deckmodel.cpp $$SRC/driver.cpp $$SRC/iconcatalog.cpp \
           $$SRC/imageimport.cpp $$SRC/liveview.cpp $$SRC/padfilewatcher.cpp $$SRC/padinfo.cpp $$SRC/padsettings.cpp $$SRC/setlist.cpp $$SRC/padlayout.cpp $$SRC/status.cpp \
           $$SRC/theme.cpp $$SRC/translator.cpp
RESOURCES += $$SRC/resources.qrc
DEFINES += HARNESS_DIR=\\\"$$PWD\\\"
BERTH_VERSION = $$system(sed -n 's/^pkgver=//p' $$PWD/../../pkgbuild/PKGBUILD)
DEFINES += BERTH_VERSION=\\\"$$BERTH_VERSION\\\"
