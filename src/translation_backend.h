#pragma once

#include <QObject>
#include <QString>

namespace cact {

enum class TranslationLanguage { English, Korean, Japanese };

struct TranslationRequest {
    QString text;
    TranslationLanguage source;
    TranslationLanguage target;
};

class TranslationBackend : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    [[nodiscard]] quint64 reserveRequestId() { return nextRequestId_++; }

    // A backend starts work without blocking the caller and completes each accepted request once.
    virtual void submit(quint64 requestId, TranslationRequest request) = 0;

signals:
    void finished(quint64 requestId, const QString &text, bool succeeded);

private:
    quint64 nextRequestId_ = 0;
};

} // namespace cact
