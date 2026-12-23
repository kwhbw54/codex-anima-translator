#pragma once

#include "translation_backend.h"

#include <QProcess>
#include <QRect>
#include <QTimer>

#include <optional>

namespace cact {

class RegionTranslation final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString original READ original NOTIFY changed)
    Q_PROPERTY(QString translation READ translation NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString destination READ destination NOTIFY destinationChanged)
    Q_PROPERTY(bool external READ external NOTIFY destinationChanged)

public:
    enum class Mode { Translate, ReviewFirst };
    explicit RegionTranslation(TranslationBackend &backend, QObject *parent = nullptr, Mode mode = Mode::Translate);
    ~RegionTranslation() override;
    void setBackend(TranslationBackend &backend);
    void setReviewDestination(TranslationBackend &backend, const QString &name, bool external);
    [[nodiscard]] bool busy() const { return capturing_ || pending_.has_value(); }
    [[nodiscard]] QString destination() const { return destination_; }
    [[nodiscard]] bool external() const { return external_; }
    Q_INVOKABLE bool hasSlang(const QString &text) const;
    Q_INVOKABLE void translateReviewed(const QString &text, const QString &approvedDestination);

    [[nodiscard]] bool available() const;
    [[nodiscard]] QString original() const { return original_; }
    [[nodiscard]] QString translation() const { return translation_; }
    [[nodiscard]] QString status() const { return status_; }
    void start(quintptr window, const QRect &region);
    Q_INVOKABLE void clear();

signals:
    void changed();
    void destinationChanged();
    void previewReady(const QString &text);

private:
    void readOutput();
    void finishCapture(int exitCode, QProcess::ExitStatus exitStatus);
    void stopCapture(const QString &status);
    void killCapture();
    bool showSlang(const QString &body);
    void translateOriginal();

    const Mode mode_;
    QString destination_;
    bool external_ = false;
    TranslationBackend *backend_ = nullptr;
    const QString helperPath_;
    const QString pythonPath_;
    QProcess capture_;
    QTimer timer_;
    QByteArray text_;
    bool capturing_ = false;
    std::optional<quint64> pending_;
    TranslationLanguage source_ = TranslationLanguage::English;
    QString original_;
    QString translation_;
    QString status_;
};

} // namespace cact
