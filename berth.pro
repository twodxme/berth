QT += core gui qml quick quickcontrols2 dbus svg concurrent

CONFIG += c++17 release
TARGET = berth
TEMPLATE = app

HEADERS += \
    src/actionlibrary.h \
    src/appcatalog.h \
    src/apprules.h \
    src/cli.h \
    src/deckmodel.h \
    src/driver.h \
    src/filepicker.h \
    src/iconcatalog.h \
    src/imageimport.h \
    src/liveview.h \
    src/setlist.h \
    src/status.h \
    src/padfilewatcher.h \
    src/padlayout.h \
    src/padinfo.h \
    src/padsettings.h \
    src/portalfilepicker.h \
    src/theme.h \
    src/translator.h \
    src/wiring.h

SOURCES += \
    src/actionlibrary.cpp \
    src/appcatalog.cpp \
    src/apprules.cpp \
    src/cli.cpp \
    src/deckmodel.cpp \
    src/driver.cpp \
    src/iconcatalog.cpp \
    src/liveview.cpp \
    src/setlist.cpp \
    src/status.cpp \
    src/main.cpp \
    src/imageimport.cpp \
    src/padfilewatcher.cpp \
    src/padlayout.cpp \
    src/padinfo.cpp \
    src/padsettings.cpp \
    src/portalfilepicker.cpp \
    src/theme.cpp \
    src/translator.cpp

RESOURCES += src/resources.qrc

# The package's version, shown in About this pad.
BERTH_VERSION = $$system(sed -n 's/^pkgver=//p' $$PWD/pkgbuild/PKGBUILD)
DEFINES += BERTH_VERSION=\\\"$$BERTH_VERSION\\\"
