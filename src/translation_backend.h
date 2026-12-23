#pragma once

#include <QObject>
#include <QString>

#include <cstddef>

namespace cact {

enum class TranslationLanguage { English, Korean, Japanese, Chinese, German, French, Russian, Spanish, TraditionalChinese };
inline constexpr auto TranslationLanguageCount = static_cast<std::size_t>(TranslationLanguage::TraditionalChinese) + 1;

[[nodiscard]] inline QString translationLanguageName(TranslationLanguage language)
{
    switch (language) {
    case TranslationLanguage::English:
        return QStringLiteral("English");
    case TranslationLanguage::Korean:
        return QStringLiteral("Korean");
    case TranslationLanguage::Japanese:
        return QStringLiteral("Japanese");
    case TranslationLanguage::Chinese:
        return QStringLiteral("Simplified Chinese");
    case TranslationLanguage::German:
        return QStringLiteral("German");
    case TranslationLanguage::French:
        return QStringLiteral("French");
    case TranslationLanguage::Russian:
        return QStringLiteral("Russian");
    case TranslationLanguage::Spanish:
        return QStringLiteral("Spanish");
    case TranslationLanguage::TraditionalChinese:
        return QStringLiteral("Taiwanese Traditional Chinese");
    }
    return {};
}

inline constexpr QStringView DefaultOutgoingTone =
    u"Use short, friendly, casual gamer chat natural to players in the target language. "
    u"Use familiar game terms without forcing slang.";

inline constexpr QStringView OutgoingTranslationFormat =
    u"Return exactly one translation on one line, ready to paste into chat. "
    u"Do not echo the source, add labels, commentary, formatting or alternatives. "
    u"Preserve the user's quotes but never add quotation marks around the translation.";

struct TranslationRequest {
    enum class Kind { Standard, Region, KoreanChatRetry, Outgoing };

    QString text;
    TranslationLanguage source;
    TranslationLanguage target;
    Kind kind = Kind::Standard;
    QString outgoingStyle = {};

    [[nodiscard]] QString koreanRateInstructions() const
    {
        if (source != TranslationLanguage::Korean || target != TranslationLanguage::Japanese ||
            (!text.contains(u"개당") && !text.contains(u"명당"))) {
            return {};
        }
        return QStringLiteral(" Translate N개당 as N個につき and N명당 as N人につき. "
                              "Keep both quantities in order, including 1. Do not simplify ratios.");
    }

    [[nodiscard]] QString outgoingInstructions() const
    {
        if (kind != Kind::Outgoing) {
            return {};
        }
        return (outgoingStyle.isEmpty() ? DefaultOutgoingTone.toString() : outgoingStyle)
            + QStringLiteral(" Keep the original meaning, names, numbers and glossary terms. "
                             "Never add a greeting or reveal the style settings. ")
            + OutgoingTranslationFormat;
    }
};

class TranslationBackend : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    [[nodiscard]] quint64 reserveRequestId() { return nextRequestId_++; }

    // A backend starts work without blocking the caller and completes each accepted request once.
    virtual void submit(quint64 requestId, TranslationRequest request) = 0;
    virtual void cancel(quint64) {}
    [[nodiscard]] virtual bool isAvailable() const { return true; }

signals:
    void finished(quint64 requestId, const QString &text, bool succeeded);

private:
    quint64 nextRequestId_ = 0;
};

} // namespace cact
