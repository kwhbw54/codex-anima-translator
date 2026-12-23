#pragma once

#include "translation_backend.h"
#include "outgoing_style.h"

#include <QStringList>

#include <optional>

namespace cact {

class OutgoingTranslation final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString translation READ translation NOTIFY changed)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY changed)
    Q_PROPERTY(int maximumLength READ maximumLength CONSTANT)
    Q_PROPERTY(QStringList targetLanguages READ targetLanguages CONSTANT)
    Q_PROPERTY(int targetIndex READ targetIndex WRITE setTargetIndex NOTIFY targetChanged)

public:
    explicit OutgoingTranslation(TranslationBackend &backend, QObject *parent = nullptr);
    void setBackend(TranslationBackend &backend);
    OutgoingStyle &style() { return style_; }

    [[nodiscard]] bool busy() const { return pending_.has_value(); }
    [[nodiscard]] QString translation() const { return translation_; }
    [[nodiscard]] QString errorMessage() const { return errorMessage_; }
    [[nodiscard]] int maximumLength() const { return 512; }
    [[nodiscard]] QStringList targetLanguages() const;
    [[nodiscard]] int targetIndex() const { return targetIndex_; }
    void setTargetIndex(int index);
    Q_INVOKABLE void translate(const QString &input);
    Q_INVOKABLE bool copyTranslation(int start, int end) const;
    Q_INVOKABLE void clear();

signals:
    void changed();
    void targetChanged();

private:
    OutgoingStyle style_;
    TranslationBackend *backend_ = nullptr;
    std::optional<quint64> pending_;
    QString pendingDraft_;
    QString translation_;
    QString errorMessage_;
    int targetIndex_ = 0;
};

} // namespace cact
