#include "diagnostic_log.h"
#include "cact_build_version.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>

#include <cstdio>
#include <cstring>

namespace cact {

namespace {

constexpr char CategoryName[] = "cact.translation";
constexpr char OpenAiCategoryName[] = "cact.openai";
constexpr qint64 MaxLogBytes = 256 * 1024;
constexpr auto LogPermissions = QFileDevice::ReadOwner | QFileDevice::WriteOwner;

struct LogSink {
    QMutex mutex;
    QFile file;
    QtMessageHandler previous = nullptr;
    bool installed = false;
};

LogSink sink;

bool openLog(QFile &file)
{
    const QFileInfo info(file);
    if (info.isSymLink() || (info.exists() && !info.isFile()) ||
        !file.open(QIODevice::WriteOnly | QIODevice::Append, LogPermissions)) {
        return false;
    }
    if (!file.setPermissions(LogPermissions)) {
        file.close();
        return false;
    }
    return true;
}

void rotateLog(QFile &file)
{
    const auto path = file.fileName();
    const auto archive = path + QStringLiteral(".1");
    file.close();
    if (!QFileInfo::exists(archive) || QFile::remove(archive)) {
        static_cast<void>(QFile::rename(path, archive));
    }
    static_cast<void>(openLog(file));
}

QByteArray buildInfo()
{
#ifdef Q_OS_WIN
    constexpr auto platform = "Windows";
#else
    constexpr auto platform = "Linux";
#endif
    return QByteArray("CACT version=" CACT_VERSION " revision=" CACT_REVISION " platform=") + platform + " Qt=" + qVersion();
}

void recordMessage(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    QtMessageHandler previous;
    {
        const QMutexLocker locker(&sink.mutex);
        previous = sink.previous;
        // These categories carry fixed fields and redacted diagnostics.
        const bool isOpenAi = context.category && std::strcmp(context.category, OpenAiCategoryName) == 0;
        if (sink.file.isOpen() && context.category && (isOpenAi || std::strcmp(context.category, CategoryName) == 0)) {
            const auto now = QDateTime::currentDateTime();
            const auto entry = (now.toOffsetFromUtc(now.offsetFromUtc()).toString(Qt::ISODateWithMs) + u' ' +
                                message.left(isOpenAi ? 64 * 1024 : 512) + u'\n').toUtf8();
            if (sink.file.size() + entry.size() > MaxLogBytes) {
                rotateLog(sink.file);
                if (sink.file.isOpen()) {
                    sink.file.write(buildInfo() + " (continued)\n");
                }
            }
            if (sink.file.isOpen()) {
                sink.file.write(entry);
                sink.file.flush();
            }
        }
    }
    if (previous) {
        previous(type, context, message);
    } else {
        std::fprintf(stderr, "%s\n", qPrintable(qFormatLogMessage(type, context, message)));
    }
}

} // namespace

QLoggingCategory &activityLog()
{
    static QLoggingCategory category(CategoryName, QtWarningMsg);
    return category;
}

QLoggingCategory &openAiDiagnosticLog()
{
    static QLoggingCategory category(OpenAiCategoryName, QtWarningMsg);
    return category;
}

QString DiagnosticLog::version()
{
    return QStringLiteral(CACT_VERSION);
}

DiagnosticLog::DiagnosticLog(const QString &path)
    : lock_(path + QStringLiteral(".lock"))
{
    if (path.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath()) || !lock_.tryLock(0)) {
        return;
    }
    QMutexLocker locker(&sink.mutex);
    if (sink.installed) {
        return;
    }
    sink.file.setFileName(path);
    if (openLog(sink.file)) {
        previousInfo_ = activityLog().isInfoEnabled();
        activityLog().setEnabled(QtInfoMsg, true);
        sink.previous = qInstallMessageHandler(recordMessage);
        sink.installed = true;
        enabled_ = true;
        locker.unlock();
        qCInfo(activityLog, "%s", buildInfo().constData());
    }
}

DiagnosticLog::~DiagnosticLog()
{
    if (enabled_) {
        const QMutexLocker locker(&sink.mutex);
        qInstallMessageHandler(sink.previous);
        activityLog().setEnabled(QtInfoMsg, previousInfo_);
        sink.file.close();
        sink.installed = false;
    }
}

QString DiagnosticLog::defaultPath()
{
    auto state = qEnvironmentVariable("XDG_STATE_HOME");
    if (!QDir::isAbsolutePath(state) || state.isEmpty()) {
        state = QDir::home().filePath(QStringLiteral(".local/state"));
    }
    return QDir(state).filePath(QStringLiteral("CACT/cact.log"));
}

} // namespace cact
