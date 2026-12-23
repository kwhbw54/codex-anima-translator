#pragma once

#include "chat_rules.h"

#include <algorithm>
#include <functional>

namespace cact {

inline constexpr QStringView BracketedDungeonLevels =
    uR"(\[\h*[1-9][0-9]{1,2}(?:\h*,\h*[1-9][0-9]{1,2}){0,5}\h*dun(?:geon)?s?\h*\])";

inline const QString &englishDungeonPattern()
{
    static const auto pattern = [] {
        QStringList names;
        for (const auto &dungeon : chatRules().dungeons) {
            names.append(dungeon.english);
            if (!dungeon.abbreviation.isEmpty()) {
                names.append(dungeon.abbreviation);
            }
            names.append(dungeon.englishAliases);
            names.append(dungeon.englishHardAliases);
        }
        std::ranges::stable_sort(names, std::greater{}, &QString::size);
        for (auto &name : names) {
            name = QRegularExpression::escape(name).replace(QStringLiteral(R"(\ )"), QStringLiteral(R"(\h+)"));
        }
        return QStringLiteral(R"((?:hard\h+)?(?:%1)(?:\h*hard)?)").arg(names.join(u'|'));
    }();
    return pattern;
}

inline const QString &dungeonMinimumLevelPattern()
{
    static const auto level = QStringLiteral(
        R"((?:(?:lv\.?|level)\h*)?(?:\+\h*[1-9][0-9]{0,2}|[1-9][0-9]{0,2}\h*\+{1,2}))");
    static const auto pattern = QStringLiteral(R"((?:\(\h*%1\h*\)|\[\h*%1\h*\]|%1))").arg(level);
    return pattern;
}

struct DungeonName {
    const DungeonTerm *term = nullptr;
    bool hard = false;

    bool operator==(const DungeonName &) const = default;
};

inline DungeonName englishDungeonName(QStringView name)
{
    auto base = name.toString().simplified();
    bool hard = base.startsWith(u"hard ", Qt::CaseInsensitive);
    if (hard) {
        base.remove(0, 5);
    }
    if (base.endsWith(u"hard", Qt::CaseInsensitive)) {
        base.chop(4);
        base = base.trimmed();
        hard = true;
    }
    const auto matches = [&base](QStringView alias) { return base.compare(alias, Qt::CaseInsensitive) == 0; };
    for (const auto &dungeon : chatRules().dungeons) {
        if (std::ranges::any_of(dungeon.englishHardAliases, matches)) {
            return {&dungeon, true};
        }
        if ((!dungeon.abbreviation.isEmpty() && base.compare(dungeon.abbreviation, Qt::CaseInsensitive) == 0) ||
            matches(dungeon.english) || std::ranges::any_of(dungeon.englishAliases, matches)) {
            return {&dungeon, hard};
        }
    }
    return {};
}

inline DungeonName koreanDungeonName(QStringView name)
{
    if (!name.isEmpty()) {
        const auto matches = [name](QStringView alias) { return alias == name; };
        for (const auto &dungeon : chatRules().dungeons) {
            if (std::ranges::any_of(dungeon.koreanAliases, matches)) {
                return {&dungeon, false};
            }
            if (std::ranges::any_of(dungeon.koreanHardAliases, matches)) {
                return {&dungeon, true};
            }
        }
    }
    return {};
}

} // namespace cact
