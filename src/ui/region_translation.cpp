#include "region_translation.h"

#include "chat_rules.h"
#include "chat_translation.h"
#include "diagnostic_log.h"
#include "translation_http.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QStringConverter>

#include <utility>

#ifdef Q_OS_UNIX
#include <signal.h>
#include <unistd.h>
#endif

namespace cact {

RegionTranslation::RegionTranslation(TranslationBackend &backend, QObject *parent, Mode mode)
    : QObject(parent)
    , mode_(mode)
    , helperPath_(QCoreApplication::applicationDirPath() + QStringLiteral("/cact-window-region"))
    , pythonPath_(QStandardPaths::findExecutable(QStringLiteral("python3")))
{
    capture_.setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_UNIX
    capture_.setChildProcessModifier([] { ::setpgid(0, 0); });
#endif
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, [this] { stopCapture(tr("範囲の読み取りが時間切れです。")); });
    connect(&capture_, &QProcess::readyReadStandardOutput, this, &RegionTranslation::readOutput);
    connect(&capture_, &QProcess::finished, this, &RegionTranslation::finishCapture);
    connect(&capture_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (capturing_ && error == QProcess::FailedToStart) {
            stopCapture(tr("OCRを起動できませんでした。"));
        }
    });
    setBackend(backend);
}

void RegionTranslation::setBackend(TranslationBackend &backend)
{
    if (backend_ == &backend) {
        return;
    }
    if (backend_) {
        clear();
        disconnect(backend_, nullptr, this, nullptr);
    }
    backend_ = &backend;
    connect(backend_, &TranslationBackend::finished, this, [this](quint64 id, const QString &text, bool succeeded) {
        if (pending_ != id) {
            return;
        }
        pending_.reset();
        if (succeeded && text.simplified() == original_.simplified()) {
            status_ = tr("読み取った原文を表示しています。");
            qCInfo(activityLog, "Region translation returned unchanged text");
        } else if (const auto *failure = translationVerificationFailure(original_, source_, text, succeeded)) {
            status_ = tr("訳文を確認できなかったため、原文を表示します。");
            qCInfo(activityLog, "Region translation rejected (%s)", failure);
        } else {
            translation_ = text;
            status_.clear();
            qCInfo(activityLog, "Region translation accepted");
        }
        emit changed();
    });
}

RegionTranslation::~RegionTranslation()
{
    capture_.disconnect(this);
    if (capture_.state() != QProcess::NotRunning) {
        killCapture();
        capture_.waitForFinished(1000);
    }
}

bool RegionTranslation::available() const
{
    return !pythonPath_.isEmpty() && QFileInfo(helperPath_).isExecutable();
}

void RegionTranslation::start(quintptr window, const QRect &region)
{
    clear();
    QFile script(QStringLiteral(":/cact/screen_chat_ocr.py"));
    if (!available() || !script.open(QIODevice::ReadOnly) || capture_.state() != QProcess::NotRunning) {
        status_ = tr("範囲の読み取りを開始できませんでした。");
        emit changed();
        return;
    }
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove(QStringLiteral("OPENAI_API_KEY"));
    if (const auto library = environment.value(QStringLiteral("CACT_OCR_LIBRARY_PATH")); !library.isEmpty()) {
        environment.insert(QStringLiteral("LD_LIBRARY_PATH"), library);
    }
    capture_.setProcessEnvironment(environment);
    status_ = tr("読み取り中…");
    capturing_ = true;
    timer_.start(10000);
    capture_.start(pythonPath_, {QStringLiteral("-B"), QStringLiteral("-c"), QString::fromUtf8(script.readAll()),
                                QStringLiteral("--selection"), QStringLiteral("--capture"), helperPath_,
                                QStringLiteral("--window"), QString::number(window),
                                QStringLiteral("--region"), QString::number(region.x()), QString::number(region.y()),
                                QString::number(region.width()), QString::number(region.height())}, QIODevice::ReadOnly);
    emit changed();
}

void RegionTranslation::readOutput()
{
    const auto output = capture_.readAllStandardOutput();
    if (capturing_) {
        if (output.size() > HttpTranslationBackend::MaxRequestBytes - text_.size()) {
            stopCapture(tr("文字が多すぎます。範囲を狭めてください。"));
        } else {
            text_.append(output);
        }
    }
}

void RegionTranslation::finishCapture(int exitCode, QProcess::ExitStatus exitStatus)
{
    readOutput();
    if (!capturing_) {
        return;
    }
    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        qCInfo(activityLog, "Region OCR failed (exit code %d)", exitCode);
        stopCapture(exitCode == 3 ? tr("文字が多すぎます。範囲を狭めてください。")
                    : tr("範囲を読み取れませんでした。ゲーム画面とOCRの設定を確認してください。"));
        return;
    }
    capturing_ = false;
    timer_.stop();
    QStringDecoder decoder(QStringDecoder::Utf8);
    original_ = QString(decoder(text_)).trimmed();
    text_.clear();
    if (decoder.hasError() || original_.isEmpty()) {
        qCInfo(activityLog, "Region OCR returned no readable text");
        original_.clear();
        status_ = tr("範囲内に読み取れる文字がありませんでした。");
        emit changed();
        return;
    }
    if (mode_ == Mode::ReviewFirst) {
        const auto text = std::exchange(original_, {});
        status_.clear();
        emit changed();
        emit previewReady(text);
        return;
    }
    if (!showSlang(original_)) {
        translateOriginal();
    }
}

void RegionTranslation::setReviewDestination(TranslationBackend &backend, const QString &name, bool external)
{
    if (mode_ != Mode::ReviewFirst || (backend_ == &backend && destination_ == name && external_ == external)) {
        return;
    }
    clear();
    setBackend(backend);
    destination_ = name;
    external_ = external;
    emit destinationChanged();
}

bool RegionTranslation::hasSlang(const QString &text) const
{
    return !chatRules().translateSlang(text).isEmpty();
}

bool RegionTranslation::showSlang(const QString &body)
{
    auto gloss = chatRules().translateSlang(body);
    if (gloss.isEmpty()) {
        return false;
    }
    original_ = body;
    status_.clear();
    translation_ = std::move(gloss);
    emit changed();
    return true;
}

void RegionTranslation::translateReviewed(const QString &text, const QString &approvedDestination)
{
    if (mode_ != Mode::ReviewFirst || busy()) {
        return;
    }
    const auto body = text.trimmed();
    if (showSlang(body)) {
        return;
    }
    if (destination_.isEmpty() || (external_ ? approvedDestination != destination_ : !approvedDestination.isEmpty())) {
        return;
    }
    clear();
    if (!backend_->isAvailable()) {
        status_ = tr("翻訳サービス連携で接続を確認してください。");
        emit changed();
        return;
    }
    if (body.isEmpty() || body.toUtf8().size() > HttpTranslationBackend::MaxRequestBytes) {
        status_ = tr("翻訳したい発言を1件ずつ入力してください。");
        emit changed();
        return;
    }
    original_ = body;
    translateOriginal();
}

void RegionTranslation::translateOriginal()
{
    constexpr auto kind = TranslationRequest::Kind::Region;
    const auto source = inferSourceLanguage(original_, kind);
    if (!source) {
        qCInfo(activityLog, "Region OCR returned text without a supported source language");
        status_ = tr("読み取った原文を表示しています。");
        emit changed();
        return;
    }
    source_ = *source;
    status_ = tr("翻訳中…");
    const auto id = backend_->reserveRequestId();
    pending_ = id;
    emit changed();
    if (pending_ == id) {
        backend_->submit(id, {original_, source_, TranslationLanguage::Japanese, kind});
    }
}

void RegionTranslation::stopCapture(const QString &status)
{
    timer_.stop();
    capturing_ = false;
    text_.clear();
    killCapture();
    status_ = status;
    emit changed();
}

void RegionTranslation::killCapture()
{
    if (capture_.state() == QProcess::NotRunning) {
        return;
    }
#ifdef Q_OS_UNIX
    // The Python process also owns the capture helper and Tesseract.
    const auto pid = static_cast<pid_t>(capture_.processId());
    if (pid > 0 && ::kill(-pid, SIGKILL) == 0) {
        return;
    }
#endif
    capture_.kill();
}

void RegionTranslation::clear()
{
    if (const auto request = std::exchange(pending_, std::nullopt)) {
        backend_->cancel(*request);
    }
    original_.clear();
    translation_.clear();
    stopCapture({});
}

} // namespace cact
