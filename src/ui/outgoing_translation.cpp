#include "outgoing_translation.h"

#include <QClipboard>
#include <QGuiApplication>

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

} // namespace

OutgoingTranslation::OutgoingTranslation(TranslationBackend &backend, QObject *parent)
    : QObject(parent)
{
    setBackend(backend);
}

void OutgoingTranslation::setBackend(TranslationBackend &backend)
{
    if (backend_) {
        clear();
        if (backend_ == &backend) {
            return;
        }
        disconnect(backend_, nullptr, this, nullptr);
    }
    backend_ = &backend;
    connect(backend_, &TranslationBackend::finished, this,
            [this](quint64 requestId, const QString &text, bool succeeded) {
                if (pending_ != requestId) {
                    return;
                }
                pending_.reset();
                const auto line = text.simplified();
                const bool hasControl = std::any_of(line.cbegin(), line.cend(), [](QChar character) {
                    return character.category() == QChar::Other_Control;
                });
                if (succeeded && !line.isEmpty() && !hasControl) {
                    translation_ = line;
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
    emit changed();
    backend_->submit(requestId, {draft, TranslationLanguage::Japanese, targets[targetIndex_].language,
                                TranslationRequest::Kind::Outgoing});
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
    translation_.clear();
    errorMessage_.clear();
    if (pending) {
        backend_->cancel(*pending);
    }
    emit changed();
}

} // namespace cact
