#pragma once

#include "core/WorkingTreeChange.h"

#include <QString>
#include <QStringList>

#include <vector>

namespace StatusParser {

QString normalizeGitPath(QString path);
QString normalizePorcelainLine(QString line);
QString pathFromPorcelainLine(const QString &line);
bool parsePorcelainLine(const QString &line, WorkingTreeChange *change);

// `git status --porcelain -z` / `--name-only -z` helpers. NUL separation keeps
// paths with spaces, quotes, CR or newlines intact.
QStringList splitNulSeparated(const QString &output);
std::vector<WorkingTreeChange> parsePorcelainZOutput(const QString &output);

} // namespace StatusParser
