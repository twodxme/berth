# The package's version (pkgver in pkgbuild/PKGBUILD), shown in About this
# pad. It goes into berth_version.h in the build folder, rewritten only when
# it changes, so a new pkgver rebuilds what includes it and nothing else.
BERTH_VERSION = $$system(sed -n 's/^pkgver=//p' $$PWD/pkgbuild/PKGBUILD)
isEmpty(BERTH_VERSION): error("Cannot read pkgver from $$PWD/pkgbuild/PKGBUILD")
BERTH_VERSION_HEADER = $$OUT_PWD/berth_version.h
BERTH_VERSION_LINE = "$${LITERAL_HASH}define BERTH_VERSION \"$$BERTH_VERSION\""
BERTH_VERSION_OLD = $$cat($$BERTH_VERSION_HEADER, lines)
!equals(BERTH_VERSION_OLD, $$BERTH_VERSION_LINE) {
    !write_file($$BERTH_VERSION_HEADER, BERTH_VERSION_LINE): error("Cannot write $$BERTH_VERSION_HEADER")
}
INCLUDEPATH += $$OUT_PWD
DEPENDPATH += $$OUT_PWD
