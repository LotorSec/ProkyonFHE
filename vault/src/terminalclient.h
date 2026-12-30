#pragma once

#include <QStringList>

// Arguments exclude argv[0]. The client never opens a vault itself.
int runTerminalClient(QStringList args, const QString &runtime);
QString terminalCommandHelp();
