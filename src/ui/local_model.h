#pragma once

#include "local_chat.h"

#include <memory>
#include <optional>

namespace cact {

class LocalModel final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY backendChanged)
    Q_PROPERTY(int engine READ engine NOTIFY backendChanged)
    Q_PROPERTY(QString model READ model NOTIFY backendChanged)
    Q_PROPERTY(int port READ port NOTIFY backendChanged)
    Q_PROPERTY(bool translateParty READ translateParty WRITE setTranslateParty NOTIFY translatePartyChanged)
    Q_PROPERTY(bool testing READ testing NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)

public:
    explicit LocalModel(const QString &profile);
    bool active() const { return backend_ != nullptr; }
    int engine() const { return config_.engine; }
    QString model() const { return config_.model; }
    int port() const { return config_.port; }
    bool translateParty() const { return translateParty_; }
    void setTranslateParty(bool enabled);
    bool testing() const { return probe_.has_value(); }
    QString status() const { return status_; }
    TranslationBackend *backend() const { return backend_.get(); }
    void setDictionary(const TermDictionary &dictionary);

    Q_INVOKABLE void use(int engine, const QString &model, int port);
    Q_INVOKABLE void disable();
    Q_INVOKABLE void testTranslation();

signals:
    void backendChanged();
    void translatePartyChanged();
    void changed();

private:
    void replace(bool enabled);
    void save();

    const QString path_;
    LocalChatConfig config_;
    bool translateParty_ = false;
    const TermDictionary *dictionary_ = nullptr;
    std::unique_ptr<LocalChatBackend> backend_;
    QString status_;
    QElapsedTimer elapsed_;
    std::optional<quint64> probe_;
};

} // namespace cact
