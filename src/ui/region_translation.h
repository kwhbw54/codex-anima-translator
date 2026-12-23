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

public:
    explicit RegionTranslation(TranslationBackend &backend, QObject *parent = nullptr);
    ~RegionTranslation() override;
    void setBackend(TranslationBackend &backend);

    [[nodiscard]] bool available() const;
    [[nodiscard]] QString original() const { return original_; }
    [[nodiscard]] QString translation() const { return translation_; }
    [[nodiscard]] QString status() const { return status_; }
    void start(quintptr window, const QRect &region);
    void clear();

signals:
    void changed();

private:
    void readOutput();
    void finishCapture(int exitCode, QProcess::ExitStatus exitStatus);
    void stopCapture(const QString &status);
    void killCapture();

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
