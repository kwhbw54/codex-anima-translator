#include "local_model.h"

#include "chat_translation.h"

#include <QDir>
#include <QSettings>

namespace cact {
namespace {
constexpr QStringView TestMessage = u"Please wait near the north gate.";
}

LocalModel::LocalModel(const QString &profile)
    : path_(profile.isEmpty() ? QString{} : QDir(profile).filePath(QStringLiteral("local-model.ini")))
{
    if (path_.isEmpty()) {
        return;
    }
    QSettings settings(path_, QSettings::IniFormat);
    const auto engine = settings.value("local/engine", 0).toInt();
    config_.engine = engine >= 0 && engine <= LocalChatConfig::Ollama
        ? static_cast<LocalChatConfig::Engine>(engine) : LocalChatConfig::LlamaCpp;
    config_.model = settings.value("local/model", config_.model).toString();
    config_.port = settings.value("local/port", config_.port).toInt();
    translateParty_ = settings.value("local/translateParty", false).toBool();
    if (settings.value("local/enabled", false).toBool()) {
        // A broken or offline local selection must never turn on a cloud route.
        replace(true);
    }
}

void LocalModel::setDictionary(const TermDictionary &dictionary)
{
    dictionary_ = &dictionary;
    if (backend_) {
        backend_->setDictionary(dictionary_);
    }
}

void LocalModel::use(int engine, const QString &model, int port)
{
    if (testing()) {
        return;
    }
    if (engine < 0 || engine > LocalChatConfig::Ollama) {
        return;
    }
    LocalChatConfig selection{static_cast<LocalChatConfig::Engine>(engine), model.trimmed(), port};
    if (selection.endpoint().isEmpty()) {
        status_ = tr("ローカルモデルの名前とポート番号（1〜65535）を確認してください。");
        emit changed();
        return;
    }
    if (selection.engine != config_.engine || selection.model != config_.model || selection.port != config_.port) {
        translateParty_ = false;
        emit translatePartyChanged();
    }
    config_ = selection;
    replace(true);
    save();
}

void LocalModel::setTranslateParty(bool enabled)
{
    if (!active() || translateParty_ == enabled) {
        return;
    }
    translateParty_ = enabled;
    emit translatePartyChanged();
    save();
}

void LocalModel::disable()
{
    if (active() && !testing()) {
        replace(false);
        save();
    }
}

void LocalModel::replace(bool enabled)
{
    // Keep the previous instance alive until consumers detach their pending requests.
    auto previous = std::move(backend_);
    if (enabled) {
        backend_ = std::make_unique<LocalChatBackend>(config_);
        backend_->setDictionary(dictionary_);
        status_ = tr("ローカル専用 · %1（ポート %2）").arg(config_.model).arg(config_.port);
        connect(backend_.get(), &TranslationBackend::finished, this,
                [this](quint64 id, const QString &result, bool ok) {
            if (id != probe_) {
                return;
            }
            probe_.reset();
            const auto failure = translationVerificationFailure(TestMessage.toString(), TranslationLanguage::English,
                                                               result, ok);
            status_ = failure ? tr("翻訳を確認できません。サーバーの起動、モデル名、ポートを確認してください。")
                              : tr("接続テスト成功（%1 ms） %2").arg(elapsed_.elapsed()).arg(result.left(100));
            emit changed();
        });
    } else {
        status_.clear();
    }
    emit backendChanged();
    emit changed();
}

void LocalModel::save()
{
    if (!path_.isEmpty()) {
        QSettings settings(path_, QSettings::IniFormat);
        settings.setValue("local/engine", engine());
        settings.setValue("local/model", model());
        settings.setValue("local/port", port());
        settings.setValue("local/enabled", active());
        settings.setValue("local/translateParty", translateParty_);
        settings.sync();
        if (settings.status() == QSettings::NoError) {
            return;
        }
    }
    status_ += tr(" 次回起動用の設定を保存できませんでした。");
    emit changed();
}

void LocalModel::testTranslation()
{
    if (!active() || testing()) {
        return;
    }
    probe_ = backend_->reserveRequestId();
    status_ = tr("合成文で翻訳を確認しています…");
    elapsed_.start();
    emit changed();
    backend_->submit(*probe_, {TestMessage.toString(), TranslationLanguage::English, TranslationLanguage::Japanese});
}

} // namespace cact
