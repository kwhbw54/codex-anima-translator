#pragma once

#include "translation_backend.h"

#include <QList>
#include <QStringView>

#include <array>
#include <map>
#include <optional>

namespace cact {

class TermDictionary final {
public:
    struct Hint {
        QString source;
        QString target;
    };

    struct DungeonAliasObservation {
        QString alias;
        QString dungeon;
        int needed = 0;
        int present = 0;
        int capacity = 0;
    };

    static constexpr int MaxRows = 8192;
    static constexpr qsizetype MaxTermUnits = 96;
    static constexpr qsizetype MaxHints = 8;

    TermDictionary();
    [[nodiscard]] static std::optional<TermDictionary> load(const QString &path);
    [[nodiscard]] QString glossaryInstruction(const TranslationRequest &request) const;
    [[nodiscard]] QString lookup(QStringView term, TranslationLanguage source, TranslationLanguage target) const;
    [[nodiscard]] QList<Hint> hints(QStringView text, TranslationLanguage source, TranslationLanguage target) const;
    void loadLearnedDungeonAliases(const QString &path);
    void observePublicDungeonAlias(const QString &message);
    void observeDungeonAlias(const DungeonAliasObservation &observation);
    [[nodiscard]] QStringView learnedDungeon(QStringView alias) const;

private:
    struct WithoutChatRules {};
    explicit TermDictionary(WithoutChatRules) {}

    static constexpr auto LanguageCount = TranslationLanguageCount;
    using Row = std::array<QString, LanguageCount>;

    struct Target {
        QString text;
        bool ambiguous = false;
    };

    struct TermLess {
        using is_transparent = void;
        bool operator()(QStringView left, QStringView right) const { return left.compare(right) < 0; }
    };

    struct LearnedAlias {
        enum class State { Candidate, Confirmed, Conflict };

        QString dungeon;
        std::array<int, 3> recruitment;
        State state = State::Candidate;
    };

    using LearnedAliases = std::map<QString, LearnedAlias, TermLess>;

    [[nodiscard]] static std::optional<LearnedAliases> readLearnedAliases(const QString &path);
    [[nodiscard]] QString learnedDungeonLabel(QStringView alias) const;
    void applyChatRules();
    void add(const Row &row);
    std::array<std::map<QString, std::array<Target, LanguageCount>, TermLess>, LanguageCount> terms_;
    QString learnedAliasesPath_;
    LearnedAliases learnedAliases_;
};

} // namespace cact
