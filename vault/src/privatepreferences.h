#pragma once
#include <QString>

// Personal uses only the generic configuration root. Never turn a missing
// root into a path relative to the working directory or filesystem root.
QString personalConfigRoot(const QString &testHome = {});

// Validate only the two UI preference files. Returns a resolved parent path
// with the original basename, or an empty string when access is unavailable.
QString privatePreferences(const QString &path, bool writing);
