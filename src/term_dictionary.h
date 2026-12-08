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

    static constexpr int MaxRows = 8192;
    static constexpr qsizetype MaxTermUnits = 96;
    static constexpr qsizetype MaxHints = 8;

    [[nodiscard]] static std::optional<TermDictionary> load(const QString &path);
    [[nodiscard]] QString lookup(QStringView term, TranslationLanguage source, TranslationLanguage target) const;
    [[nodiscard]] QList<Hint> hints(QStringView text, TranslationLanguage source, TranslationLanguage target) const;

private:
    static constexpr std::size_t LanguageCount = 3;
    using Row = std::array<QString, LanguageCount>;

    struct Target {
        QString text;
        bool ambiguous = false;
    };

    struct TermLess {
        using is_transparent = void;
        bool operator()(QStringView left, QStringView right) const { return left.compare(right) < 0; }
    };

    void add(const Row &row);
    std::array<std::map<QString, std::array<Target, LanguageCount>, TermLess>, LanguageCount> terms_;
};

} // namespace cact
