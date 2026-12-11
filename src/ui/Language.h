#pragma once

#include <QString>

class QTranslator;

namespace Language {

enum class Mode {
    Auto,
    English,
    Russian,
};

QString modeToString(Mode mode);
Mode modeFromString(const QString &value, bool *ok = nullptr);

// Persisted in QSettings (key "ui/language"), default is Mode::Auto.
Mode savedMode();
void saveMode(Mode mode);

// Returns a translator for the mode, or nullptr for English. In Auto mode the
// system locale decides; unsupported locales fall back to English.
QTranslator *createTranslator(Mode mode);

// Name of the language actually used for a mode ("en", "ru", or empty).
QString resolvedLanguage(Mode mode);

} // namespace Language
