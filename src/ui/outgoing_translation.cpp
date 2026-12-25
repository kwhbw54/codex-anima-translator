#include "outgoing_translation.h"

#include "diagnostic_log.h"
#include "japanese_output.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <utility>

namespace cact {
namespace {

struct TargetLanguage {
    TranslationLanguage language;
    const char *name;
};

constexpr std::array targets{
    TargetLanguage{TranslationLanguage::English, QT_TRANSLATE_NOOP("cact::OutgoingTranslation", "英語")},
    TargetLanguage{TranslationLanguage::Chinese, QT_TRANSLATE_NOOP("cact::OutgoingTranslation", "中国語（簡体）")},
    TargetLanguage{TranslationLanguage::Korean, QT_TRANSLATE_NOOP("cact::OutgoingTranslation", "韓国語")},
    TargetLanguage{TranslationLanguage::German, QT_TRANSLATE_NOOP("cact::OutgoingTranslation", "ドイツ語")},
    TargetLanguage{TranslationLanguage::French, QT_TRANSLATE_NOOP("cact::OutgoingTranslation", "フランス語")},
    TargetLanguage{TranslationLanguage::Russian, QT_TRANSLATE_NOOP("cact::OutgoingTranslation", "ロシア語")},
    TargetLanguage{TranslationLanguage::TraditionalChinese, QT_TRANSLATE_NOOP("cact::OutgoingTranslation", "中国語（繁体・台湾）")},
    TargetLanguage{TranslationLanguage::Spanish, QT_TRANSLATE_NOOP("cact::OutgoingTranslation", "スペイン語")},
};

bool quoted(QStringView text)
{
    if (text.size() < 2) {
        return false;
    }
    constexpr QStringView opening = u"\"“＂「『«„";
    constexpr QStringView closing = u"\"”＂」』»“";
    const auto index = opening.indexOf(text.front());
    return index >= 0 && text.back() == closing.at(index);
}

QString outgoingLine(QString text, const QString &draft)
{
    // Check the echoed source against this request, rather than searching for
    // "Translation:" anywhere inside a player's message.
    static const QRegularExpression echo(QStringLiteral(
        R"(\A(?:(?:the\h+)?user(?:'s)?\h+message|original(?:\h+text)?|原文)(?:\h+is)?\h*[:：]\s*)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression label(QStringLiteral(
        R"(\A(?:here(?:'s|\h+is)\h+the\h+)?(?:\*\*)?(?:translation|translated\h+text|訳文|翻訳|英訳)(?:\*\*)?\h*[:：](?:\*\*)?\s*)"),
        QRegularExpression::CaseInsensitiveOption);
    text = text.trimmed();
    const auto prefix = echo.match(text);
    if (prefix.hasMatch()) {
        text = text.mid(prefix.capturedEnd());
        if (text.startsWith(draft)) {
            text.remove(0, draft.size());
        } else if (quoted(QStringView(text).left(draft.size() + 2)) &&
                   QStringView(text).mid(1, draft.size()) == draft) {
            text.remove(0, draft.size() + 2);
        } else {
            return {};
        }
        text = text.trimmed();
    }
    const auto heading = label.match(text);
    if (heading.hasMatch()) {
        text = text.mid(heading.capturedEnd());
    } else if (prefix.hasMatch()) {
        return {};
    }

    // Only select an alternative when each candidate is explicitly quoted.
    // A slash in a party count or a quotation in the draft is part of the chat.
    static const QRegularExpression separator(QStringLiteral(
        R"((?<=["”＂」』»“])\s*[/／]\s*(?=["“＂「『«„]))"));
    if (quoted(text) && !draft.contains(separator)) {
        const auto choices = text.split(separator);
        if (!std::ranges::all_of(choices, [](const auto &choice) { return quoted(choice); })) {
            return {};
        }
        text = choices.first();
    }
    if (quoted(text) && !quoted(draft) && text.indexOf(text.back(), 1) == text.size() - 1) {
        text = text.mid(1, text.size() - 2).trimmed();
    }
    // Never join commentary or another suggestion to the line that will be pasted.
    static const QRegularExpression extra(QStringLiteral(R"(\R|</?(?:think|analysis|reasoning)>|<\|)"),
                                          QRegularExpression::CaseInsensitiveOption);
    if (text.contains(extra) || text.contains(echo) || text.contains(label) || containsTranslationReasoning(draft, text)) {
        return {};
    }
    return text.simplified();
}

} // namespace

OutgoingTranslation::OutgoingTranslation(TranslationBackend &backend, QObject *parent)
    : QObject(parent)
{
    setBackend(backend);
    connect(&style_, &OutgoingStyle::changed, this, &OutgoingTranslation::clear);
}

void OutgoingTranslation::setBackend(TranslationBackend &backend)
{
    if (backend_ == &backend) {
        return;
    }
    if (backend_) {
        clear();
        disconnect(backend_, nullptr, this, nullptr);
    }
    backend_ = &backend;
    connect(backend_, &TranslationBackend::finished, this,
            [this](quint64 requestId, const QString &text, bool succeeded) {
                if (pending_ != requestId) {
                    return;
                }
                pending_.reset();
                const auto draft = std::exchange(pendingDraft_, {});
                const auto line = succeeded ? outgoingLine(text, draft) : QString{};
                const bool hasControl = std::any_of(line.cbegin(), line.cend(), [](QChar character) {
                    return character.category() == QChar::Other_Control;
                });
                const bool accepted = !line.isEmpty() && !hasControl;
                qCInfo(activityLog, "Outgoing translation %s", accepted ? "accepted" : succeeded ? "rejected" : "failed");
                if (accepted) {
                    translation_ = line;
                } else if (succeeded) {
                    errorMessage_ = tr("訳文だけを取り出せませんでした。もう一度翻訳してください。");
                } else {
                    errorMessage_ = tr("翻訳できませんでした。翻訳サービスの状態を確認してください。");
                }
                emit changed();
            });
}

QStringList OutgoingTranslation::targetLanguages() const
{
    QStringList names;
    names.reserve(targets.size());
    for (const auto &target : targets) {
        names.append(tr(target.name));
    }
    return names;
}

void OutgoingTranslation::setTargetIndex(int index)
{
    if (index < 0 || index >= static_cast<int>(targets.size()) || index == targetIndex_) {
        return;
    }
    targetIndex_ = index;
    clear();
    emit targetChanged();
}

void OutgoingTranslation::translate(const QString &input)
{
    if (busy()) {
        return;
    }
    translation_.clear();
    errorMessage_.clear();
    const auto draft = input.simplified();
    if (draft.isEmpty() || input.size() > maximumLength()) {
        errorMessage_ = tr("%1文字以内の日本語を入力してください。").arg(maximumLength());
        emit changed();
        return;
    }
    if (!backend_->isAvailable()) {
        errorMessage_ = tr("翻訳サービスに接続されていません。連携設定を確認してください。");
        emit changed();
        return;
    }
    const auto requestId = backend_->reserveRequestId();
    pending_ = requestId;
    pendingDraft_ = draft;
    emit changed();
    backend_->submit(requestId, {draft, TranslationLanguage::Japanese, targets[targetIndex_].language,
                                TranslationRequest::Kind::Outgoing, style_.instructions()});
}

bool OutgoingTranslation::copyTranslation(int start, int end) const
{
    if (start < 0 || end <= start || end > translation_.size()) {
        return false;
    }
    QGuiApplication::clipboard()->setText(translation_.mid(start, end - start));
    return true;
}

void OutgoingTranslation::clear()
{
    if (!busy() && translation_.isEmpty() && errorMessage_.isEmpty()) {
        return;
    }
    const auto pending = std::exchange(pending_, std::nullopt);
    pendingDraft_.clear();
    translation_.clear();
    errorMessage_.clear();
    if (pending) {
        backend_->cancel(*pending);
    }
    emit changed();
}

} // namespace cact
