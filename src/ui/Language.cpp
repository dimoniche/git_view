#include "ui/Language.h"

#include <QCoreApplication>
#include <QLocale>
#include <QSettings>
#include <QTranslator>

namespace {

// Languages embedded into the binary as :/i18n/git_view_<code>.qm.
const QStringList &availableTranslations()
{
    static const QStringList codes{QStringLiteral("ru")};
    return codes;
}

QString findTranslation(const QString &code)
{
    if (!availableTranslations().contains(code, Qt::CaseInsensitive)) {
        return {};
    }

    const QString path = QStringLiteral(":/i18n/git_view_") + code.toLower();
    QTranslator probe;
    return probe.load(path) ? path : QString();
}

QString autoLanguage()
{
    for (const QString &locale : QLocale::system().uiLanguages()) {
        const QLocale parsed(locale);
        const QStringList candidates{parsed.name().section(QLatin1Char('_'), 0, 0),
                                     parsed.name().section(QLatin1Char('-'), 0, 0)};
        for (const QString &candidate : candidates) {
            if (!candidate.isEmpty()
                && availableTranslations().contains(candidate, Qt::CaseInsensitive)) {
                return candidate.toLower();
            }
        }
    }
    return {};
}

QString codeForMode(Language::Mode mode)
{
    switch (mode) {
    case Language::Mode::Russian:
        return QStringLiteral("ru");
    case Language::Mode::English:
        return QStringLiteral("en");
    case Language::Mode::Auto:
        break;
    }
    return autoLanguage();
}

} // namespace

namespace Language {

QString modeToString(Mode mode)
{
    switch (mode) {
    case Mode::English:
        return QStringLiteral("en");
    case Mode::Russian:
        return QStringLiteral("ru");
    case Mode::Auto:
        break;
    }
    return QStringLiteral("auto");
}

Mode modeFromString(const QString &value, bool *ok)
{
    const QString normalized = value.trimmed().toLower();
    if (normalized.isEmpty() || normalized == QLatin1String("auto")) {
        if (ok) {
            *ok = true;
        }
        return Mode::Auto;
    }
    if (normalized == QLatin1String("en")) {
        if (ok) {
            *ok = true;
        }
        return Mode::English;
    }
    if (normalized == QLatin1String("ru")) {
        if (ok) {
            *ok = true;
        }
        return Mode::Russian;
    }
    if (ok) {
        *ok = false;
    }
    return Mode::Auto;
}

Mode savedMode()
{
    QSettings settings;
    bool ok = true;
    const Mode mode =
        modeFromString(settings.value(QStringLiteral("ui/language")).toString(), &ok);
    return ok ? mode : Mode::Auto;
}

void saveMode(Mode mode)
{
    QSettings settings;
    settings.setValue(QStringLiteral("ui/language"), modeToString(mode));
}

QString resolvedLanguage(Mode mode)
{
    return codeForMode(mode);
}

QTranslator *createTranslator(Mode mode)
{
    const QString code = codeForMode(mode);
    if (code.isEmpty() || code == QLatin1String("en")) {
        return nullptr;
    }

    const QString path = findTranslation(code);
    if (path.isEmpty()) {
        return nullptr;
    }

    auto *translator = new QTranslator(QCoreApplication::instance());
    if (!translator->load(path)) {
        delete translator;
        return nullptr;
    }
    return translator;
}

} // namespace Language
