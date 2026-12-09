#pragma once

#include <QStringList>
#include <QTextStream>

// The display-free commands: `set list [--json]`, `set activate <folder>`
// and `--version`.
// `args` excludes the program name. Returns the exit code: 0, or 1 with the
// reason on `err` (a failed CLI call, a bad command line). Help goes to `out`
// and exits 0 when asked for, to `err` and exits 1 when it is a mistake.
//
// The streamdock program and sets root come from BERTH_STREAMDOCK and
// BERTH_SETS_ROOT, the same overrides the window reads.
int runCli(const QStringList &args, QTextStream &out, QTextStream &err);

// True for the commands main() must run without a window.
bool isCliCommand(const QString &arg);
