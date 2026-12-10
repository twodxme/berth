QT += core gui network quick quickcontrols2 testlib dbus svg concurrent
CONFIG += c++17 testcase
TARGET = berth_tests
TEMPLATE = app

INCLUDEPATH += ../src

HEADERS += ../src/actionlibrary.h ../src/animationimport.h ../src/appcatalog.h ../src/apprules.h ../src/cli.h ../src/deckmodel.h ../src/driver.h ../src/iconcatalog.h ../src/imageimport.h ../src/keyclipboard.h ../src/liveview.h ../src/setlist.h ../src/setfilestamp.h ../src/singleinstance.h ../src/imagekeeper.h ../src/status.h ../src/padlayout.h ../src/padfilewatcher.h ../src/padinfo.h ../src/padsettings.h ../src/theme.h ../src/translator.h ../src/wiring.h
SOURCES += berth_tests.cpp ../src/actionlibrary.cpp ../src/animationimport.cpp ../src/appcatalog.cpp ../src/apprules.cpp ../src/cli.cpp ../src/deckmodel.cpp ../src/driver.cpp ../src/iconcatalog.cpp ../src/imageimport.cpp ../src/keyclipboard.cpp ../src/liveview.cpp ../src/setlist.cpp ../src/setfilestamp.cpp ../src/singleinstance.cpp ../src/imagekeeper.cpp ../src/status.cpp ../src/padlayout.cpp ../src/padfilewatcher.cpp ../src/padinfo.cpp ../src/padsettings.cpp ../src/theme.cpp ../src/translator.cpp
RESOURCES += ../src/resources.qrc
include(../version.pri)
