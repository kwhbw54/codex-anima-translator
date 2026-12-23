#include "openai_connection.h"

#include "chat_translation.h"
#include "diagnostic_log.h"

#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSettings>
#include <QUuid>
#include <QUrlQuery>

#include <algorithm>
#include <array>
#include <utility>

namespace cact {
namespace {

constexpr qsizetype MaxHelperOutput = 128 * 1024;
constexpr QStringView TestMessage = u"Please meet at the north gate.";

QString settingsFile(const QString &profile)
{
    return profile.isEmpty() ? QString{} : QDir(profile).filePath(QStringLiteral("openai.ini"));
}

QString preference(const QString &account, const QString &key)
{
    // Preserve the original profile and its choices on upgrade.
    return account == u"plan" ? QStringLiteral("openai/") + key
                              : QStringLiteral("accounts/") + account + u'/' + key;
}

void logConnectionFailure(const QJsonObject &event)
{
    auto diagnostic = event.value("diagnostic").toObject();
    const auto stage = event.value("stage").toString();
    diagnostic.insert("stage", stage.isEmpty() ? QStringLiteral("credential_helper") : stage);
    diagnostic.insert("error", event.value("error").toString(QStringLiteral("invalid_result")));
    const auto status = event.value("http_status").toInt();
    if (status > 0) {
        diagnostic.insert("http_status", status);
    }
    qCWarning(openAiDiagnosticLog, "OpenAI connection failed %s",
              QJsonDocument(diagnostic).toJson(QJsonDocument::Compact).constData());
}

QString helperProgram()
{
#ifdef Q_OS_WIN
    const auto bundled = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("python/python.exe"));
    return QFileInfo(bundled).isFile() ? bundled : QString{};
#else
    return QFileInfo(QStringLiteral("/usr/bin/secret-tool")).isExecutable() ? QStringLiteral("/usr/bin/python3")
                                                                           : QString{};
#endif
}

} // namespace

OpenAiConnection::OpenAiConnection(QString profileDirectory, QString helperScript, QObject *parent, bool chatGptOnly,
                                   QUrl geminiTestEndpoint)
    : TranslationBackend(parent)
    , profileDirectory_(std::move(profileDirectory))
    , helperScript_(std::move(helperScript))
    , chatGptOnly_(chatGptOnly)
    , canRemember_(!profileDirectory_.isEmpty() && QFileInfo(helperScript_).isFile() &&
                   !helperProgram().isEmpty())
    , gemini_(std::move(geminiTestEndpoint))
    , localModel_(profileDirectory_)
{
    if (!profileDirectory_.isEmpty()) {
        const QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
        geminiSelected_ = settings.value(QStringLiteral("openai/provider")).toString() == u"gemini";
        const QRegularExpression keySlot(QStringLiteral("\\Agemini(?:-[0-9a-f]{32})?\\z"));
        for (const auto &slot : settings.value(QStringLiteral("gemini/keys")).toStringList()) {
            if (keySlot.match(slot).hasMatch() && !geminiKeys_.contains(slot)) {
                geminiKeys_.append(slot);
            }
        }
        // Existing installations used the main profile for their only saved key.
        if (geminiKeys_.isEmpty() && (geminiSelected_ || settings.value(QStringLiteral("gemini/saved")).toBool())) {
            geminiKeys_.append(QStringLiteral("gemini"));
        }
        const auto selected = settings.value(QStringLiteral("gemini/selected")).toString();
        selectedGeminiKey_ = geminiKeys_.contains(selected) ? selected : geminiKeys_.value(0);
        geminiFallback_ = !chatGptOnly_ && geminiSelected_ &&
            settings.value(preference(selectedGeminiKey_, QStringLiteral("ollamaFirst")), false).toBool();
    }
    if (chatGptOnly_ && !profileDirectory_.isEmpty()) {
        const QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
        const QRegularExpression slotPattern(QStringLiteral("\\Aplan-[0-9a-f]{32}\\z"));
        const auto saved = settings.value(QStringLiteral("openai/accounts")).toStringList();
        for (const auto &slot : saved) {
            if (slotPattern.match(slot).hasMatch() && !accounts_.contains(slot)) {
                accounts_.append(slot);
            }
        }
        const auto selected = settings.value(QStringLiteral("openai/account")).toString();
        if (accounts_.contains(selected)) {
            activeAccount_ = selected;
        }
        privateChatTranslationEnabled_ = settings.value(preference(activeAccount_, QStringLiteral("translatePrivateChat")), false).toBool();
    }
    helper_.setProgram(helperProgram());
    helper_.setStandardErrorFile(QProcess::nullDevice());
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove(QStringLiteral("OPENAI_API_KEY"));
    environment.remove(QStringLiteral("GEMINI_API_KEY"));
    environment.remove(QStringLiteral("GOOGLE_API_KEY"));
    environment.remove(QStringLiteral("PYTHONPATH"));
    environment.remove(QStringLiteral("PYTHONHOME"));
    helper_.setProcessEnvironment(environment);
    timeout_.setSingleShot(true);
    refresh_.setSingleShot(true);
    refresh_.setTimerType(Qt::PreciseTimer);
    connect(&helper_, &QProcess::started, this, [this] {
        if (!input_.isEmpty()) {
            helper_.write(input_);
            input_.clear();
        }
        helper_.closeWriteChannel();
    });
    connect(&helper_, &QProcess::readyReadStandardOutput, this, &OpenAiConnection::readHelperOutput);
    connect(&helper_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        readHelperOutput();
        finish(exitCode == 0 && status == QProcess::NormalExit);
    });
    connect(&helper_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (!canceled_) {
            qCWarning(openAiDiagnosticLog, "ChatGPT credential helper process error (%d)", static_cast<int>(error));
        }
        if (error == QProcess::FailedToStart) {
            finish(false);
        }
    });
    connect(&timeout_, &QTimer::timeout, this, [this] {
        result_ = QJsonObject{{"error", "helper_timeout"}, {"stage", "credential_helper"}};
        helper_.kill();
    });
    connect(&backend_, &OpenAiTranslationBackend::planPaused, this, [this](int httpStatus,
                                                                        OpenAiTranslationBackend::PlanPauseReason reason) {
        expiresAt_ = 0;
        refresh_.stop();
        recoveryAttempts_ = 0;
        using enum OpenAiTranslationBackend::PlanPauseReason;
        switch (reason) {
        case Authentication:
            status_ = tr("OpenAIが認証情報を受け付けませんでした。「ChatGPTで続ける」から再認証してください。");
            break;
        case Permission:
            status_ = tr("このアカウントまたはワークスペースでは、CACTでChatGPTプランを使う権限がありません。");
            break;
        case AccessDenied:
            status_ = tr("OpenAIが翻訳リクエストへのアクセスを拒否しました。アカウントとワークスペースの設定を確認してください。");
            break;
        case UsageLimit:
            status_ = tr("ChatGPTで利用が制限されています。ChatGPTの利用状況を確認してください。");
            break;
        }
        if (httpStatus >= 400) {
            status_ += tr("（HTTP %1）").arg(httpStatus);
        }
        if (!chatGptOnly_) {
            emit connectionRequested();
        }
        emit changed();
    });
    connect(&gemini_, &GeminiTranslationBackend::requestFailed, this, [this](int status) {
        if (!geminiSelected_) {
            return;
        }
        if (!connected()) {
            geminiFailure_ = tr("Geminiが認証を拒否しました。APIキーと利用権限を確認し、キーを再入力してください。");
        } else if (status == 400) {
            geminiFailure_ = tr("Geminiがリクエストを受け付けませんでした。APIキーと設定を確認してください。");
        } else if (status == 429) {
            geminiFailure_ = tr("Geminiの利用上限に達しました。時間をおいて再度お試しください。");
        } else if (status == 404) {
            geminiFailure_ = tr("指定されたGeminiモデルを利用できません。");
        } else {
            geminiFailure_ = tr("Geminiから完全な訳文を取得できませんでした。");
        }
        if (status >= 400) {
            geminiFailure_ += tr("（HTTP %1）").arg(status);
        }
        status_ = geminiFailure_;
        if (!connected()) {
            emit connectionRequested();
        }
        emit changed();
    });
    for (auto *service : {static_cast<TranslationBackend *>(&backend_), static_cast<TranslationBackend *>(&gemini_)}) {
        connect(service, &TranslationBackend::finished, this, [this, service](quint64 id, const QString &text, bool ok) {
            const bool current = (service == &gemini_) == geminiSelected_;
            emit finished(id, current ? text : QString{}, current && ok);
        });
    }
    connect(this, &TranslationBackend::finished, this, [this](quint64 id, const QString &text, bool succeeded) {
        if (id != testRequestId_) {
            return;
        }
        testRequestId_.reset();
        const auto failure = translationVerificationFailure(TestMessage.toString(), TranslationLanguage::English, text, succeeded);
        if (connected() && !(geminiSelected_ && failure && !geminiFailure_.isEmpty())) {
            const auto model = models_.value(selectedModelIndex_).name;
            status_ = failure ? tr("接続テストの訳文を確認できませんでした（%1）。").arg(model)
                              : tr("接続テスト成功（%1） · %2").arg(model, text);
        }
        qCInfo(activityLog, "%s synthetic translation test %s", geminiSelected_ ? "Gemini" : "ChatGPT",
               failure ? "failed" : "succeeded");
        emit changed();
    });
    connect(&localModel_, &LocalModel::backendChanged, this, [this] {
        if (localModel_.active()) {
            if (refresh_.isActive()) {
                refresh_.stop();
                recoveryAttempts_ = 0;
                deferredRestore_ = true;
            }
        } else if (std::exchange(deferredRestore_, false)) {
            restore(true, {});
        }
    });
    connect(&refresh_, &QTimer::timeout, this, [this] {
        if (busy()) {
            refresh_.start(1000);
        } else {
            start(Operation::RefreshPlan, QStringLiteral("load-plan"));
        }
    });
}

void OpenAiConnection::submit(quint64 id, TranslationRequest request)
{
    if (geminiSelected_) {
        gemini_.submit(id, std::move(request));
    } else {
        backend_.submit(id, std::move(request));
    }
}

void OpenAiConnection::cancel(quint64 id)
{
    backend_.cancel(id);
    gemini_.cancel(id);
}

void OpenAiConnection::setDictionary(const TermDictionary &dictionary)
{
    backend_.setDictionary(dictionary);
    gemini_.setDictionary(dictionary);
    localModel_.setDictionary(dictionary);
}

OpenAiConnection::~OpenAiConnection()
{
    helper_.disconnect(this);
    if (helper_.state() != QProcess::NotRunning) {
        helper_.kill();
        helper_.waitForFinished(1000);
    }
}

bool OpenAiConnection::busy() const
{
    return operation_ != Operation::Idle;
}

bool OpenAiConnection::restoring() const
{
    return operation_ == Operation::RestorePlan || operation_ == Operation::RestoreGemini ||
           (operation_ == Operation::RestoreKey && !connected()) ||
           operation_ == Operation::RefreshPlan ||
           (operation_ == Operation::Idle && recoveryAttempts_ > 0 && refresh_.isActive());
}

void OpenAiConnection::bindTranslation(ChatTranslation &translation)
{
    const auto selectLocal = [this, &translation] { translation.setLiveLocalBackend(localModel_.backend()); };
    selectLocal();
    connect(&localModel_, &LocalModel::backendChanged, &translation, selectLocal);
    const auto selectCloud = [this, &translation] {
        using Route = ChatTranslation::CloudRoute;
        translation.setCloudRoute(!geminiSelected_ ? Route::OpenAiFallback :
                                  geminiFallback_ ? Route::GeminiFallback : Route::GeminiDirect);
    };
    selectCloud();
    connect(this, &OpenAiConnection::cloudRouteChanged, &translation, selectCloud);
    translation.setCloudRestoring(restoring());
    connect(this, &OpenAiConnection::changed, &translation, [this, &translation] {
        translation.setCloudRestoring(restoring());
    });
    if (chatGptOnly_) {
        const auto permissions = [this, &translation] {
            using Scope = ChatTranslation::PrivateChatScope;
            auto scope = Scope::None;
            if (localModel_.active()) {
                if (localModel_.translateParty()) {
                    scope = Scope::LocalParty;
                }
            } else if (geminiPrivateChatEnabled()) {
                scope = Scope::GeminiGroups;
            } else if (privateChatTranslationEnabled()) {
                scope = Scope::ChatGptGroups;
            }
            translation.setPrivateChatScope(scope);
        };
        permissions();
        connect(this, &OpenAiConnection::privateChatTranslationChanged, &translation, permissions);
        connect(this, &OpenAiConnection::geminiPrivateChatChanged, &translation, permissions);
        connect(&localModel_, &LocalModel::backendChanged, &translation, permissions);
        connect(&localModel_, &LocalModel::translatePartyChanged, &translation, permissions);
    }
}

bool OpenAiConnection::signingIn() const
{
    return operation_ == Operation::SignIn;
}

QStringList OpenAiConnection::modelNames() const
{
    QStringList names;
    if (connected()) {
        for (const auto &model : models_) {
            names.append(model.name);
        }
    }
    return names;
}

void OpenAiConnection::updatePlanStatus()
{
    const auto &model = models_.at(selectedModelIndex_).name;
    status_ = signedInEmail_.isEmpty() ? tr("ChatGPTプランで連携済み · %1").arg(model)
                                       : tr("ChatGPTプランで連携済み · %1 · %2").arg(signedInEmail_, model);
}

void OpenAiConnection::selectModel(int index)
{
    if (busy() || testingTranslation() || index < 0 || index >= models_.size() || index == selectedModelIndex_) {
        return;
    }
    const auto &model = models_.at(index);
    if (geminiSelected_ ? !gemini_.setModel(model.slug) : !backend_.setChatGptModel(model.slug)) {
        return;
    }
    selectedModelIndex_ = index;
    if (geminiSelected_) {
        status_ = tr("Gemini APIで連携済み · %1").arg(model.name);
        if (selectedGeminiKey_.isEmpty()) {
            emit changed();
            return;
        }
    } else {
        updatePlanStatus();
    }
    QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
    settings.setValue(preference(geminiSelected_ ? selectedGeminiKey_ : activeAccount_, QStringLiteral("model")), model.slug);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        status_ += tr(" 次回起動用のモデル設定は保存できませんでした。");
        qCWarning(openAiDiagnosticLog, "Translation model preference could not be saved");
    }
    emit changed();
}

void OpenAiConnection::testTranslation()
{
    if (busy() || selectedModelIndex() < 0 || testingTranslation()) {
        return;
    }
    testRequestId_ = reserveRequestId();
    geminiFailure_.clear();
    status_ = tr("合成文で%1の翻訳を確認しています…").arg(geminiSelected_ ? tr("Gemini") : tr("ChatGPT"));
    emit changed();
    submit(*testRequestId_, {TestMessage.toString(), TranslationLanguage::English, TranslationLanguage::Japanese});
}

void OpenAiConnection::setPrivateChatTranslationEnabled(bool enabled)
{
    if (geminiSelected_ || !chatGptOnly_ || profileDirectory_.isEmpty() || privateChatTranslationEnabled_ == enabled) {
        return;
    }
    privateChatTranslationEnabled_ = enabled;
    emit privateChatTranslationChanged(enabled);
    QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
    settings.setValue(preference(activeAccount_, QStringLiteral("translatePrivateChat")), enabled);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        status_ = tr("翻訳対象の変更を次回起動用に保存できませんでした。");
        emit changed();
    }
}

void OpenAiConnection::setGeminiPrivateChatEnabled(bool enabled)
{
    if (!chatGptOnly_ || !geminiSelected_ || geminiPrivateChat_ == enabled ||
        (enabled && (!connected() || localModel_.active()))) {
        return;
    }
    geminiPrivateChat_ = enabled;
    emit geminiPrivateChatChanged();
    saveGeminiOption(QStringLiteral("translatePrivateChat"), enabled);
}

void OpenAiConnection::setGeminiFallback(bool enabled)
{
    if (chatGptOnly_ || !geminiSelected_ || !connected() || localModel_.active() || geminiFallback_ == enabled) {
        return;
    }
    geminiFallback_ = enabled;
    emit cloudRouteChanged();
    saveGeminiOption(QStringLiteral("ollamaFirst"), enabled);
}

void OpenAiConnection::saveGeminiOption(const QString &name, bool enabled)
{
    if (!selectedGeminiKey_.isEmpty()) {
        QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
        settings.setValue(preference(selectedGeminiKey_, name), enabled);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            status_ = tr("翻訳対象の変更を次回起動用に保存できませんでした。");
            emit changed();
        }
    }
}

void OpenAiConnection::restore(bool requested, const QByteArray &environmentKey)
{
    bool usePlan = chatGptOnly_;
    if (!profileDirectory_.isEmpty()) {
        QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
        requested = requested || settings.value(QStringLiteral("openai/enabled"), false).toBool();
        usePlan = usePlan || settings.value(QStringLiteral("openai/provider")).toString() == u"chatgpt";
    }
    if (!requested) {
        qCInfo(activityLog, "OpenAI fallback disabled");
        return;
    }
    if (localModel_.active()) {
        deferredRestore_ = true;
        return;
    }
    if (geminiSelected_) {
        if (canRemember_) {
            start(Operation::RestoreGemini, QStringLiteral("load-gemini-key"), {}, selectedGeminiKey_);
        } else {
            status_ = tr("保存したGemini APIキーを復元できません。キーを再入力してください。");
            emit connectionRequested();
            emit changed();
        }
        return;
    }
    if (!usePlan && backend_.setApiKey(environmentKey)) {
        status_ = tr("APIキーで連携しました。");
        qCInfo(activityLog, "OpenAI fallback enabled (API key)");
        emit changed();
    }
    if (canRemember_) {
        start(usePlan ? Operation::RestorePlan : Operation::RestoreKey,
              usePlan ? QStringLiteral("load-plan") : QStringLiteral("load-key"));
    } else if (!connected()) {
        status_ = tr("ChatGPT連携に必要な認証機能が見つかりません。配布フォルダーと実行環境を確認してください。");
        qCWarning(activityLog, "OpenAI fallback unavailable (credentials missing)");
        emit connectionRequested();
        emit changed();
    }
}

void OpenAiConnection::signIn()
{
    if (testingTranslation()) {
        return;
    }
    if (!canRemember_) {
        status_ = tr("ChatGPTログインにはシステムのキーチェーンが必要です。");
        emit changed();
        return;
    }
    start(Operation::SignIn, QStringLiteral("sign-in"));
}

QStringList OpenAiConnection::accountNames() const
{
    QStringList names;
    for (qsizetype i = 0; i < accounts_.size(); ++i) {
        names.append(tr("登録 %1").arg(i + 1));
    }
    return names;
}

void OpenAiConnection::signInAnotherAccount()
{
    if (chatGptOnly_ && canRemember_ && !busy() && !testingTranslation()) {
        const auto slot = QStringLiteral("plan-") + QUuid::createUuid().toString(QUuid::Id128);
        start(Operation::SignIn, QStringLiteral("sign-in"), {}, slot);
    }
}

void OpenAiConnection::signInSavedAccount(int index)
{
    if (chatGptOnly_ && canRemember_ && !testingTranslation() && index >= 0 && index < accounts_.size()) {
        start(Operation::SignIn, QStringLiteral("sign-in"), {}, accounts_.at(index));
    }
}

void OpenAiConnection::rememberRegistration()
{
    if (!chatGptOnly_ || pendingAccount_.isEmpty() || accounts_.contains(pendingAccount_)) {
        return;
    }
    accounts_.append(pendingAccount_);
    QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
    settings.setValue(QStringLiteral("openai/accounts"), accounts_);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        qCWarning(openAiDiagnosticLog, "ChatGPT registration preference could not be saved");
    }
}

void OpenAiConnection::cancelSignIn()
{
    if (signingIn()) {
        canceled_ = true;
        qCInfo(activityLog, "ChatGPT authorization canceled before completion");
        helper_.kill();
        emit changed();
    }
}

void OpenAiConnection::copySignInLink()
{
    if (signInLinkReady()) {
        // The system browser may receive a returning-account hint. Clipboard
        // history and sync must never receive an ID token or email address.
        auto publicLink = signInUrl_;
        QUrlQuery query(publicLink);
        query.removeAllQueryItems(QStringLiteral("id_token_hint"));
        query.removeAllQueryItems(QStringLiteral("login_hint"));
        publicLink.setQuery(query);
        QGuiApplication::clipboard()->setText(publicLink.toString(QUrl::FullyEncoded));
        status_ = tr("認証リンクをコピーしました。このPCのブラウザーのアドレスバーに貼り付けてください。");
        emit changed();
    }
}

void OpenAiConnection::openSignInLink()
{
    if (signInLinkReady()) {
        openBrowser(signInUrl_);
    }
}

void OpenAiConnection::openKeyPage()
{
    if (!chatGptOnly_) {
        openBrowser(QUrl(QStringLiteral("https://platform.openai.com/api-keys")));
    }
}

void OpenAiConnection::openUsagePage()
{
    openBrowser(QUrl(QStringLiteral("https://chatgpt.com/settings/usage")));
}

void OpenAiConnection::openGeminiKeyPage()
{
    openBrowser(QUrl(QStringLiteral("https://aistudio.google.com/apikey")));
}

void OpenAiConnection::openGeminiUsagePage()
{
    openBrowser(QUrl(QStringLiteral("https://aistudio.google.com/usage")));
}

void OpenAiConnection::selectGemini(bool selected)
{
    if (geminiSelected_ == selected) {
        return;
    }
    if (selected) {
        backend_.clearCredential();
    } else {
        gemini_.clearCredential();
        geminiPrivateChat_ = false;
        geminiFallback_ = false;
    }
    geminiSelected_ = selected;
    emit cloudRouteChanged();
    emit privateChatTranslationChanged(privateChatTranslationEnabled());
    emit geminiPrivateChatChanged();
    emit geminiSelectedChanged(selected);
}

bool OpenAiConnection::activateGemini(const QByteArray &key, const QString &slot)
{
    const bool replacing = geminiSelected_ && (gemini_.isAvailable() || slot != selectedGeminiKey_);
    if (!gemini_.setApiKey(key)) {
        return false;
    }
    // A different key must never inherit permission or queued private messages.
    if (geminiPrivateChat_) {
        geminiPrivateChat_ = false;
        emit geminiPrivateChatChanged();
    }
    selectedGeminiKey_ = slot;
    refresh_.stop();
    expiresAt_ = 0;
    recoveryAttempts_ = 0;
    geminiFailure_.clear();
    models_.clear();
    for (const auto &model : GeminiTranslationBackend::Models) {
        models_.append({model.slug.toString(), model.name.toString()});
    }
    selectedModelIndex_ = 0;
    geminiFallback_ = false;
    if (!slot.isEmpty() && geminiKeys_.contains(slot)) {
        const QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
        const auto preferred = settings.value(preference(slot, QStringLiteral("model"))).toString();
        for (int i = 1; i < models_.size(); ++i) {
            if (models_.at(i).slug == preferred && gemini_.setModel(preferred)) {
                selectedModelIndex_ = i;
                break;
            }
        }
        geminiPrivateChat_ = chatGptOnly_ && settings.value(preference(slot, QStringLiteral("translatePrivateChat")), false).toBool();
        geminiFallback_ = !chatGptOnly_ && settings.value(preference(slot, QStringLiteral("ollamaFirst")), false).toBool();
    }
    if (geminiSelected_) {
        if (replacing) {
            emit cloudRouteChanged();
        }
        emit geminiPrivateChatChanged();
    } else {
        selectGemini(true);
    }
    status_ = tr("Gemini APIキーを設定しました。「接続テスト」で翻訳を確認してください。");
    return true;
}

void OpenAiConnection::useGeminiKey(const QString &key, bool remember)
{
    if (busy() || testingTranslation()) {
        return;
    }
    const auto value = key.trimmed().toUtf8();
    if (!GeminiTranslationBackend::isValidApiKey(value)) {
        status_ = tr("Google AI Studioで発行したGemini APIキーを入力してください。");
    } else if (remember && canRemember_) {
        const auto slot = geminiKeys_.isEmpty() ? QStringLiteral("gemini")
            : QStringLiteral("gemini-") + QUuid::createUuid().toString(QUuid::Id128);
        start(Operation::SaveGemini, QStringLiteral("save-gemini-key"), value, slot);
        return;
    } else if (activateGemini(value)) {
        status_ = tr("今回の起動中はGeminiを使用します。「接続テスト」で確認できます。");
    }
    emit changed();
}

QStringList OpenAiConnection::geminiKeyNames() const
{
    QStringList names;
    for (qsizetype i = 0; i < geminiKeys_.size(); ++i) {
        names.append(tr("保存キー %1").arg(i + 1));
    }
    return names;
}

int OpenAiConnection::activeGeminiKeyIndex() const
{
    return static_cast<int>(geminiKeys_.indexOf(selectedGeminiKey_));
}

void OpenAiConnection::useSavedGeminiKey()
{
    selectSavedGeminiKey(std::max(0, activeGeminiKeyIndex()));
}

void OpenAiConnection::selectSavedGeminiKey(int index)
{
    if (!busy() && !testingTranslation() && canRemember_ && index >= 0 && index < geminiKeys_.size()) {
        start(Operation::SelectSavedGemini, QStringLiteral("load-gemini-key"), {}, geminiKeys_.at(index));
    }
}

void OpenAiConnection::disconnectGemini()
{
    if ((!geminiSelected_ && !(geminiStored() && canRemember_)) || busy() || testingTranslation()) {
        return;
    }
    if (canRemember_ && geminiStored() && (!geminiSelected_ || !selectedGeminiKey_.isEmpty())) {
        const auto slot = geminiKeys_.at(std::max(0, activeGeminiKeyIndex()));
        start(Operation::RemoveGemini, QStringLiteral("remove-gemini-key"), {}, slot);
    } else {
        models_.clear();
        selectedModelIndex_ = -1;
        selectGemini(false);
        selectedGeminiKey_ = geminiKeys_.value(0);
        status_ = tr("今回のGemini連携を終了しました。保存キーは変更していません。");
        emit changed();
    }
}

void OpenAiConnection::finishGeminiRemoval()
{
    if (geminiSelected_) {
        models_.clear();
        selectedModelIndex_ = -1;
        selectGemini(false);
        status_ = tr("Geminiの使用を終了しました。");
    } else {
        status_ = tr("保存したGemini APIキーを削除しました。");
    }
    if (!profileDirectory_.isEmpty()) {
        QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
        geminiKeys_.removeAll(pendingAccount_);
        selectedGeminiKey_ = geminiKeys_.value(0);
        settings.remove(QStringLiteral("accounts/") + pendingAccount_);
        settings.setValue(QStringLiteral("gemini/keys"), geminiKeys_);
        settings.setValue(QStringLiteral("gemini/selected"), selectedGeminiKey_);
        settings.setValue(QStringLiteral("gemini/saved"), geminiStored());
        if (settings.value(QStringLiteral("openai/provider")).toString() == u"gemini") {
            settings.remove(QStringLiteral("openai/provider"));
            settings.setValue(QStringLiteral("openai/enabled"), false);
        }
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            status_ += tr(" 保存済みのキーまたは設定の削除を確認できませんでした。");
        }
    }
}

void OpenAiConnection::openBrowser(const QUrl &url)
{
    if (!QDesktopServices::openUrl(url)) {
        status_ = tr("ブラウザーを開けませんでした。");
        qCWarning(openAiDiagnosticLog, "Could not open browser (site: %s)", qPrintable(url.host()));
        emit changed();
    }
}

void OpenAiConnection::useApiKey(const QString &key, bool remember)
{
    if (chatGptOnly_ || busy() || testingTranslation()) {
        return;
    }
    const auto value = key.trimmed().toUtf8();
    if (!OpenAiTranslationBackend::isValidApiKey(value) || value.startsWith("AIza")) {
        status_ = tr("APIキーを入力してください。");
        emit changed();
        return;
    }
    if (remember && canRemember_) {
        start(Operation::SaveKey, QStringLiteral("save-key"), value);
    } else if (backend_.setApiKey(value)) {
        selectGemini(false);
        refresh_.stop();
        recoveryAttempts_ = 0;
        expiresAt_ = 0;
        models_.clear();
        selectedModelIndex_ = -1;
        status_ = tr("この起動中はAPIキーでフォールバックします。");
        qCInfo(activityLog, "OpenAI fallback enabled (session API key)");
        emit changed();
    }
}

void OpenAiConnection::start(Operation operation, const QString &command, const QByteArray &input, const QString &account)
{
    if (busy()) {
        return;
    }
    operation_ = operation;
    if (operation != Operation::RefreshPlan && recoveryAttempts_ > 0) {
        refresh_.stop();
        recoveryAttempts_ = 0;
    }
    pendingAccount_ = account.isEmpty() ? activeAccount_ : account;
    canceled_ = false;
    result_ = {};
    unread_.clear();
    input_ = input;
    status_ = signingIn() ? tr("認証リンクを準備しています…") : tr("認証情報を確認しています…");
    qCInfo(activityLog, "OpenAI credential operation started (%s)", qPrintable(command));
    emit changed();
    timeout_.start(signingIn() ? 360'000 : 60'000);
    // The original key stays in the main profile. Additional registrations
    // use the same OS credential helper with a dedicated profile per key.
    const auto keyProfile = pendingAccount_.startsWith(u"gemini-")
        ? QDir(profileDirectory_).filePath(pendingAccount_) : profileDirectory_;
    QStringList arguments{QStringLiteral("-B"), helperScript_, command, keyProfile};
    if (chatGptOnly_ && pendingAccount_ != u"plan" &&
        (operation == Operation::RestorePlan || operation == Operation::RefreshPlan || operation == Operation::SignIn)) {
        arguments.append(pendingAccount_);
    }
    helper_.setArguments(arguments);
    helper_.start();
}

void OpenAiConnection::readHelperOutput()
{
    unread_.append(helper_.readAllStandardOutput());
    if (unread_.size() > MaxHelperOutput) {
        unread_.clear();
        result_ = QJsonObject{{"error", "response_too_large"}, {"stage", "credential_helper"}};
        helper_.kill();
        return;
    }
    for (auto end = unread_.indexOf('\n'); end >= 0; end = unread_.indexOf('\n')) {
        const auto event = QJsonDocument::fromJson(unread_.first(end)).object();
        unread_.remove(0, end + 1);
        if (event.contains("browser")) {
            const QUrl url(event.value("browser").toString());
            if (signingIn() && !canceled_ && signInUrl_.isEmpty() && url.isValid() && url.scheme() == u"https" &&
                url.authority() == u"auth.openai.com" && url.path() == u"/api/accounts/authorize" && url.hasQuery() &&
                !url.hasFragment()) {
                signInUrl_ = url;
                const auto registration = event.value("registration").toString();
                if (registration == u"new" || registration == u"saved" || registration == u"retry") {
                    qCInfo(activityLog, "ChatGPT authorization link ready (registration: %s)",
                           qPrintable(registration));
                }
                if (registration == u"retry") {
                    timeout_.start(360'000);
                    status_ = tr("認証コードを交換できませんでした。新しいリンクを開き、同じアカウントでもう一度ログインしてください。");
                } else if (chatGptOnly_ && registration == u"saved") {
                    status_ = tr("登録済みのアカウントでログインしてください。ワークスペースのエラーが出たら、キャンセルして「別のアカウントで連携」を選んでください。");
                } else {
                    status_ = tr("このPCのブラウザーでChatGPTのログインを完了してください。");
                }
                emit changed();
            }
        } else if (event.value("progress").toString() == u"callback_received" && signingIn() && !canceled_) {
            signInUrl_.clear();
            status_ = tr("ブラウザーからの応答を受け取りました。ChatGPTとの連携を確認しています…");
            qCInfo(activityLog, "ChatGPT authorization callback received");
            emit changed();
        } else if (event.value("progress").toString() == u"authorization_retry" && signingIn()) {
            logConnectionFailure(event);
        } else if (event.value("progress").toString() == u"registration_saved" && signingIn()) {
            rememberRegistration();
        } else if (event.contains("provider") || event.contains("error")) {
            result_ = event;
        }
    }
}

bool OpenAiConnection::saveProvider(const QString &provider) const
{
    if (profileDirectory_.isEmpty()) {
        return false;
    }
    QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
    settings.setValue(QStringLiteral("openai/enabled"), true);
    settings.setValue(QStringLiteral("openai/provider"), provider);
    if (provider == u"gemini") {
        settings.setValue(QStringLiteral("gemini/saved"), true);
        settings.setValue(QStringLiteral("gemini/keys"), geminiKeys_);
        settings.setValue(QStringLiteral("gemini/selected"), selectedGeminiKey_);
    }
    if (chatGptOnly_) {
        settings.setValue(QStringLiteral("openai/account"), activeAccount_);
        settings.setValue(QStringLiteral("openai/accounts"), accounts_);
    }
    settings.sync();
    return settings.status() == QSettings::NoError;
}

bool OpenAiConnection::applyResult(Operation operation)
{
    const auto provider = result_.value("provider").toString();
    const auto token = result_.value("token").toString().toUtf8();
    if (operation == Operation::RemoveGemini) {
        if (provider != u"gemini-removed") {
            return false;
        }
        finishGeminiRemoval();
        return true;
    }
    if (operation == Operation::RestoreGemini || operation == Operation::SaveGemini ||
        operation == Operation::SelectSavedGemini) {
        if (provider != u"gemini" || !activateGemini(token, pendingAccount_)) {
            return false;
        }
        if (!geminiKeys_.contains(pendingAccount_)) {
            geminiKeys_.append(pendingAccount_);
        }
        if (operation != Operation::RestoreGemini && !saveProvider(provider)) {
            status_ += tr(" 次回起動用の設定は保存できませんでした。");
        }
        return true;
    }
    const bool plan = provider == u"chatgpt";
    if (plan != (operation == Operation::SignIn || operation == Operation::RestorePlan ||
                 operation == Operation::RefreshPlan)) {
        return false;
    }
    const auto expires = result_.value("expires_at").toInteger();
    if (plan) {
        QList<ModelChoice> models;
        const auto catalog = result_.value("models").toArray();
        for (const auto &entry : catalog) {
            const auto object = entry.toObject();
            const auto slug = object.value("slug").toString();
            const auto name = object.value("display_name").toString();
            if (OpenAiTranslationBackend::isChatGptModelName(slug) && !name.trimmed().isEmpty() && name.size() <= 192 &&
                std::ranges::find(std::as_const(models), slug, &ModelChoice::slug) == models.cend()) {
                models.append({slug, name});
            }
        }
        if (models.isEmpty() || expires <= QDateTime::currentSecsSinceEpoch()) {
            return false;
        }
        QSettings settings(settingsFile(profileDirectory_), QSettings::IniFormat);
        const auto preferred = settings.value(preference(pendingAccount_, QStringLiteral("model"))).toString();
        const auto choice = std::ranges::find(std::as_const(models), preferred, &ModelChoice::slug);
        const auto index = choice == models.cend() ? 0 : static_cast<int>(choice - models.cbegin());
        if (!backend_.setChatGptSession(token, models.at(index).slug)) {
            return false;
        }
        selectGemini(false);
        if (chatGptOnly_ && pendingAccount_ != activeAccount_) {
            rememberRegistration();
            activeAccount_ = pendingAccount_;
            const auto allowed = settings.value(preference(activeAccount_, QStringLiteral("translatePrivateChat")), false).toBool();
            if (allowed != privateChatTranslationEnabled_) {
                privateChatTranslationEnabled_ = allowed;
                emit privateChatTranslationChanged(allowed);
            }
        }
        models_ = std::move(models);
        selectedModelIndex_ = index;
        expiresAt_ = expires;
        const auto refreshAt = result_.value("refresh_at").toInteger(expiresAt_ - 60);
        const auto next = std::clamp<qint64>(refreshAt - QDateTime::currentSecsSinceEpoch(), 1, 3600);
        refresh_.start(static_cast<int>(next * 1000));
        signedInEmail_ = result_.value("email").toString();
        updatePlanStatus();
        qCInfo(activityLog, "ChatGPT model catalog contained %lld selectable models",
               static_cast<long long>(models_.size()));
    } else if (provider == u"api-key" && backend_.setApiKey(token)) {
        selectGemini(false);
        models_.clear();
        selectedModelIndex_ = -1;
        expiresAt_ = 0;
        refresh_.stop();
        status_ = tr("APIキーで連携しました。");
    } else {
        return false;
    }
    if ((operation == Operation::SignIn || operation == Operation::SaveKey) && !saveProvider(provider)) {
        status_ += tr(" 次回起動用の設定は保存できませんでした。");
        qCWarning(openAiDiagnosticLog, "OpenAI connection preference could not be saved");
    }
    qCInfo(activityLog, "OpenAI fallback enabled (%s)", plan ? "ChatGPT plan" : "API key");
    return true;
}

QString OpenAiConnection::helperError() const
{
    const auto error = result_.value("error").toString();
    const auto stage = result_.value("stage").toString();
    if (error == u"workspace_access_denied") {
        if (chatGptOnly_) {
            return tr("このアカウントでは登録先のワークスペースを利用できません。連携先を確認し、別のアカウントなら「別のアカウントで連携」を選んでください。");
        }
        return tr("OpenAIがこのアカウントのワークスペースへのアクセスを拒否しました。ブラウザーで連携先を確認してください。");
    }
    if (error == u"plan_permission_missing") {
        return tr("CACTでChatGPTプランを使う権限がありません。「ChatGPTで続ける」からプラン利用を許可してください。");
    }
    if (error == u"plan_ineligible") {
        return tr("選択したアカウントまたはワークスペースは、CACTでのChatGPTプラン利用の対象外です。");
    }
    if (error == u"invalid_client") {
        return tr("OpenAIがCACTの認証登録を無効と判定しました。登録の状態を確認してください。");
    }
    if (error == u"jwt_unavailable") {
        return tr("ChatGPTログインにはPythonのPyJWTとcryptographyが必要です。");
    }
    if (error == u"keyring") {
        return tr("システムのキーチェーンにアクセスできませんでした。");
    }
    if (canceled_ || error == u"sign_in_cancelled") {
        return tr("ChatGPTログインを終了しました。");
    }
    if (error == u"sign_in_timeout") {
        return tr("認証リンクの有効時間を過ぎました。「ChatGPTで続ける」からやり直してください。");
    }
    if (error == u"helper_timeout") {
        return tr("CACTの認証処理が制限時間内に応答しませんでした。");
    }
    if (error == u"sign_in_again") {
        if (stage == u"token_exchange") {
            const auto diagnostic = result_.value("diagnostic").toObject();
            if (diagnostic.value("attempt").toInt() == 2 && diagnostic.value("error_code").toString() == u"invalid_grant") {
                return tr("新しい認証コードも交換できませんでした（invalid_grant）。プランの利用可否は未確認です。cact.log を確認してください。");
            }
            return tr("OpenAIが認証コードを受け付けませんでした。「ChatGPTで続ける」から新しい認証を開始してください。");
        }
        return tr("認証情報を更新できませんでした。「ChatGPTで続ける」から再認証してください。");
    }
    if (error == u"refresh_wait") {
        return tr("OpenAIが認証情報の更新を受け付ける時刻まで待っています。");
    }
    if (error == u"no_key") {
        return chatGptOnly_ ? tr("「ChatGPTで続ける」から連携してください。")
                            : tr("ChatGPTで続けるか、OpenAI APIキーを入力してください。");
    }
    if (error == u"no_models") {
        return tr("このChatGPTアカウントで利用できるモデルが見つかりませんでした。");
    }
    if (error == u"busy") {
        return tr("別のCACTが連携を更新しています。少し待ってからお試しください。");
    }
    if (error == u"invalid_identity") {
        return tr("OpenAIから受け取ったアカウントの本人確認情報を検証できませんでした。");
    }
    QString step;
    if (stage == u"token_exchange") {
        step = tr("認証コードの交換");
    } else if (stage == u"identity") {
        step = tr("アカウントの確認");
    } else if (stage == u"model_catalog") {
        step = tr("利用できるモデル一覧の取得");
    } else if (stage == u"token_refresh") {
        step = tr("認証情報の更新");
    } else if (stage == u"callback") {
        return tr("ブラウザーから受け取った認証応答を処理できませんでした。「ChatGPTで続ける」から認証を開始してください。");
    }
    if (!step.isEmpty()) {
        if (error == u"network") {
            return tr("%1でOpenAIとの通信に失敗しました。").arg(step);
        }
        if (error == u"http_error") {
            return tr("%1でOpenAIからエラーが返されました。").arg(step);
        }
        if (error == u"response_too_large") {
            return tr("%1で応答がサイズ上限を超えました。").arg(step);
        }
        return tr("%1で受け取った応答を読み込めませんでした。").arg(step);
    }
    if (result_.isEmpty()) {
        return tr("CACTの認証処理から結果を受け取れませんでした。");
    }
    return tr("CACTで認証結果を読み込めませんでした。");
}

void OpenAiConnection::finish(bool succeeded)
{
    if (!busy()) {
        return;
    }
    const auto operation = std::exchange(operation_, Operation::Idle);
    timeout_.stop();
    input_.clear();
    unread_.clear();
    signInUrl_.clear();
    if (!canceled_ && succeeded && applyResult(operation)) {
        recoveryAttempts_ = 0;
        result_ = {};
        emit changed();
        return;
    }
    status_ = helperError();
    if (operation == Operation::RestoreGemini || operation == Operation::SaveGemini ||
        operation == Operation::RemoveGemini || operation == Operation::SelectSavedGemini) {
        status_ = operation == Operation::RemoveGemini ? tr("保存したGemini APIキーを削除できませんでした。")
                    : operation == Operation::SaveGemini ? tr("Gemini APIキーを保存できませんでした。保存をオフにして再度お試しください。")
                    : tr("Gemini APIキーを復元できません。キーを再入力してください。");
    }
    const auto httpStatus = result_.value("http_status").toInt();
    if (httpStatus >= 400 && httpStatus <= 599) {
        status_ += tr("（HTTP %1）").arg(httpStatus);
    }
    if (!canceled_) {
        logConnectionFailure(result_);
    }
    const auto error = result_.value("error").toString();
    const bool loadingPlan = operation == Operation::RestorePlan || operation == Operation::RefreshPlan;
    if (loadingPlan && error == u"refresh_wait") {
        backend_.clearCredential();
        expiresAt_ = 0;
        recoveryAttempts_ = 0;
        const auto retryAt = result_.value("retry_at").toInteger();
        const auto delay = std::clamp<qint64>(retryAt - QDateTime::currentSecsSinceEpoch(), 1, 3600);
        refresh_.start(static_cast<int>(delay * 1000));
    } else if (loadingPlan) {
        // Retry temporary failures even when the original session expired during the outage.
        // A rejected grant, a permission error or a usage limit needs user action.
        constexpr std::array delays{2000, 5000, 15000};
        const bool transient = error == u"network" || error == u"busy" || error == u"helper_timeout" ||
            (error == u"invalid_response" && result_.value("stage").toString() == u"model_catalog") ||
            (error == u"http_error" && (httpStatus == 408 || httpStatus >= 500));
        const auto secondsLeft = expiresAt_ - QDateTime::currentSecsSinceEpoch();
        if (transient && secondsLeft > 0 && connected()) {
            refresh_.start(static_cast<int>(std::min<qint64>(secondsLeft * 1000, 30'000)));
        } else {
            backend_.clearCredential();
            expiresAt_ = 0;
            if (transient && recoveryAttempts_ < static_cast<int>(delays.size())) {
                refresh_.start(delays.at(recoveryAttempts_++));
                status_ += tr(" 自動で再接続します。");
                qCInfo(activityLog, "Retrying ChatGPT connection (%d)", recoveryAttempts_);
            } else {
                recoveryAttempts_ = 0;
            }
        }
    }
    if ((loadingPlan || operation == Operation::RestoreKey || operation == Operation::RestoreGemini) &&
        !connected() && !refresh_.isActive()) {
        qCWarning(activityLog, "OpenAI fallback unavailable (connection required)");
        emit connectionRequested();
    } else if (operation == Operation::RestoreKey && connected()) {
        status_ = tr("APIキーで連携しました。");
    }
    result_ = {};
    emit changed();
}

} // namespace cact
