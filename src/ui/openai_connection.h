#pragma once

#include "gemini_translation.h"
#include "local_model.h"
#include "openai_translation.h"

#include <QJsonObject>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <optional>

namespace cact {

class ChatTranslation;

class OpenAiConnection final : public TranslationBackend {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool signingIn READ signingIn NOTIFY changed)
    Q_PROPERTY(bool signInLinkReady READ signInLinkReady NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool canRemember READ canRemember CONSTANT)
    Q_PROPERTY(bool chatGptOnly READ chatGptOnly CONSTANT)
    Q_PROPERTY(cact::LocalModel *localModel READ localModel CONSTANT)
    Q_PROPERTY(bool geminiSelected READ geminiSelected NOTIFY changed)
    Q_PROPERTY(bool geminiStored READ geminiStored NOTIFY changed)
    Q_PROPERTY(QStringList accountNames READ accountNames NOTIFY changed)
    Q_PROPERTY(int activeAccountIndex READ activeAccountIndex NOTIFY changed)
    Q_PROPERTY(bool privateChatTranslationEnabled READ privateChatTranslationEnabled WRITE setPrivateChatTranslationEnabled
               NOTIFY privateChatTranslationChanged)
    Q_PROPERTY(bool geminiPrivateChatEnabled READ geminiPrivateChatEnabled WRITE setGeminiPrivateChatEnabled NOTIFY geminiPrivateChatChanged)
    Q_PROPERTY(bool geminiFallback READ geminiFallback WRITE setGeminiFallback NOTIFY cloudRouteChanged)
    Q_PROPERTY(QStringList geminiKeyNames READ geminiKeyNames NOTIFY changed)
    Q_PROPERTY(int activeGeminiKeyIndex READ activeGeminiKeyIndex NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QStringList modelNames READ modelNames NOTIFY changed)
    Q_PROPERTY(int selectedModelIndex READ selectedModelIndex NOTIFY changed)
    Q_PROPERTY(bool testingTranslation READ testingTranslation NOTIFY changed)

public:
    OpenAiConnection(QString profileDirectory, QString helperScript, QObject *parent = nullptr,
                     bool chatGptOnly = false, QUrl geminiTestEndpoint = {});
    ~OpenAiConnection() override;

    [[nodiscard]] TranslationBackend *backend() { return this; }
    [[nodiscard]] bool isAvailable() const override { return connected(); }
    void submit(quint64 requestId, TranslationRequest request) override;
    void cancel(quint64 requestId) override;
    void setDictionary(const TermDictionary &dictionary);
    [[nodiscard]] bool busy() const;
    [[nodiscard]] bool restoring() const;
    [[nodiscard]] bool signingIn() const;
    [[nodiscard]] bool signInLinkReady() const { return signingIn() && !canceled_ && !signInUrl_.isEmpty(); }
    [[nodiscard]] bool connected() const { return geminiSelected_ ? gemini_.isAvailable() : backend_.isAvailable(); }
    [[nodiscard]] bool geminiSelected() const { return geminiSelected_; }
    [[nodiscard]] bool usesOpenAiApiKey() const { return backend_.usesApiKey(); }
    [[nodiscard]] bool geminiStored() const { return !geminiKeys_.isEmpty(); }
    [[nodiscard]] bool canRemember() const { return canRemember_; }
    [[nodiscard]] bool chatGptOnly() const { return chatGptOnly_; }
    [[nodiscard]] LocalModel *localModel() { return &localModel_; }
    [[nodiscard]] QStringList accountNames() const;
    [[nodiscard]] int activeAccountIndex() const { return static_cast<int>(accounts_.indexOf(activeAccount_)); }
    [[nodiscard]] bool privateChatTranslationEnabled() const { return !geminiSelected_ && privateChatTranslationEnabled_; }
    void setPrivateChatTranslationEnabled(bool enabled);
    [[nodiscard]] bool geminiPrivateChatEnabled() const { return geminiSelected_ && geminiPrivateChat_; }
    void setGeminiPrivateChatEnabled(bool enabled);
    [[nodiscard]] bool geminiFallback() const { return geminiSelected_ && geminiFallback_; }
    void setGeminiFallback(bool enabled);
    [[nodiscard]] QStringList geminiKeyNames() const;
    [[nodiscard]] int activeGeminiKeyIndex() const;
    [[nodiscard]] QString status() const { return status_; }
    [[nodiscard]] QStringList modelNames() const;
    [[nodiscard]] int selectedModelIndex() const { return connected() ? selectedModelIndex_ : -1; }
    [[nodiscard]] bool testingTranslation() const { return testRequestId_.has_value(); }
    void restore(bool requested, const QByteArray &environmentKey);
    void bindTranslation(ChatTranslation &translation);

    Q_INVOKABLE void signIn();
    Q_INVOKABLE void signInAnotherAccount();
    Q_INVOKABLE void signInSavedAccount(int index);
    Q_INVOKABLE void cancelSignIn();
    Q_INVOKABLE void copySignInLink();
    Q_INVOKABLE void openSignInLink();
    Q_INVOKABLE void openKeyPage();
    Q_INVOKABLE void openUsagePage();
    Q_INVOKABLE void selectModel(int index);
    Q_INVOKABLE void testTranslation();
    Q_INVOKABLE void useApiKey(const QString &key, bool remember);
    Q_INVOKABLE void useGeminiKey(const QString &key, bool remember);
    Q_INVOKABLE void useSavedGeminiKey();
    Q_INVOKABLE void selectSavedGeminiKey(int index);
    Q_INVOKABLE void openGeminiUsagePage();
    Q_INVOKABLE void openGeminiKeyPage();
    Q_INVOKABLE void disconnectGemini();

signals:
    void changed();
    void geminiSelectedChanged(bool selected);
    void connectionRequested();
    void privateChatTranslationChanged(bool enabled);
    void geminiPrivateChatChanged();
    void cloudRouteChanged();

private:
    enum class Operation { Idle, SignIn, RestorePlan, RestoreKey, SaveKey, RefreshPlan,
                           RestoreGemini, SelectSavedGemini, SaveGemini, RemoveGemini };
    struct ModelChoice { QString slug; QString name; };

    void start(Operation operation, const QString &command, const QByteArray &input = {}, const QString &account = {});
    void rememberRegistration();
    void openBrowser(const QUrl &url);
    void readHelperOutput();
    void finish(bool succeeded);
    bool applyResult(Operation operation);
    void selectGemini(bool selected);
    void saveGeminiOption(const QString &name, bool enabled);
    bool activateGemini(const QByteArray &key, const QString &slot = {});
    void finishGeminiRemoval();
    void updatePlanStatus();
    [[nodiscard]] bool saveProvider(const QString &provider) const;
    [[nodiscard]] QString helperError() const;

    const QString profileDirectory_;
    const QString helperScript_;
    const bool chatGptOnly_;
    const bool canRemember_;
    OpenAiTranslationBackend backend_{QByteArray{}};
    GeminiTranslationBackend gemini_;
    LocalModel localModel_;
    bool deferredRestore_ = false;
    bool geminiSelected_ = false;
    QStringList geminiKeys_;
    QString selectedGeminiKey_;
    bool geminiPrivateChat_ = false;
    bool geminiFallback_ = false;
    QString geminiFailure_;
    QProcess helper_;
    QTimer timeout_;
    QTimer refresh_;
    Operation operation_ = Operation::Idle;
    QByteArray unread_;
    QByteArray input_;
    QJsonObject result_;
    QUrl signInUrl_;
    QString status_;
    QStringList accounts_{QStringLiteral("plan")};
    QString activeAccount_ = QStringLiteral("plan");
    QString pendingAccount_;
    QString signedInEmail_;
    QList<ModelChoice> models_;
    int selectedModelIndex_ = -1;
    std::optional<quint64> testRequestId_;
    qint64 expiresAt_ = 0;
    int recoveryAttempts_ = 0;
    bool canceled_ = false;
    bool privateChatTranslationEnabled_ = false;
};

} // namespace cact
