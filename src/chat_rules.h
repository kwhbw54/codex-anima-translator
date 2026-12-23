#pragma once

#include "translation_backend.h"

#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QStringList>
#include <QStringView>

#include <array>

namespace cact {

struct DungeonTerm {
    QString abbreviation;
    QString english;
    QString japaneseFallback;
    QString shortName;
    QStringList koreanAliases;
    QStringList koreanHardAliases;
    QStringList englishAliases;
    QStringList englishHardAliases;
    int level = 0;
};

struct ChatRules {
    struct Phrase {
        QString japanese;
        QString exclamation;
    };

    struct Pattern {
        QRegularExpression expression;
        QString japanese;
    };

    struct Slang {
        QString id;
        QString japanese;
        QString warm;
        QHash<QString, QString> after;
    };

    QList<DungeonTerm> dungeons;
    std::array<QHash<QString, QString>, TranslationLanguageCount> terms;
    QHash<QString, QString> roleLabels;
    QString englishRoles;
    QString koreanRoles;
    QString koreanFieldAreas;
    QHash<QString, Phrase> phrases;
    QHash<QString, Slang> slang;
    QList<Pattern> patterns;

    [[nodiscard]] QString translatePattern(const QString &text) const;
    [[nodiscard]] QString translateSlang(QStringView message, const QString &previous = {},
                                         QString *matched = nullptr, QStringView saved = {}) const;
};

// Configure once at startup, before building the dictionary or using any translation patterns.
[[nodiscard]] QString initializeChatRules(const QString &path, bool createIfMissing);
[[nodiscard]] const ChatRules &chatRules();
[[nodiscard]] QString chatTranslationContext(TranslationRequest::Kind kind);

} // namespace cact
