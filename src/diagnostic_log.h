#pragma once

#include <QLockFile>
#include <QLoggingCategory>

namespace cact {

QLoggingCategory &activityLog();
QLoggingCategory &openAiDiagnosticLog();

class DiagnosticLog final {
public:
    explicit DiagnosticLog(const QString &path);
    ~DiagnosticLog();

    [[nodiscard]] static QString version();
    [[nodiscard]] static QString defaultPath();
    [[nodiscard]] bool isEnabled() const { return enabled_; }

private:
    QLockFile lock_;
    bool enabled_ = false;
    bool previousInfo_ = false;
};

} // namespace cact
