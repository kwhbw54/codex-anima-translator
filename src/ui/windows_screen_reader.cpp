#include "windows_screen_reader.h"

#include "chat_translation.h"
#include "windows_game_window.h"

#include <QBuffer>
#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QScreen>

namespace cact {
namespace {

BOOL CALLBACK collectGame(HWND candidate, LPARAM context)
{
    auto &games = *reinterpret_cast<QList<HWND> *>(context);
    if (isCodexAnimaWindow(candidate) && !IsIconic(candidate)) {
        games.append(candidate);
    }
    return games.size() < 2;
}

QRect clientBounds(HWND game)
{
    RECT rect{};
    POINT origin{};
    if (!GetClientRect(game, &rect) || !ClientToScreen(game, &origin)) {
        return {};
    }
    return {int(origin.x), int(origin.y), int(rect.right), int(rect.bottom)};
}

// Read only the chosen portion of the foreground game's client area.
// Do not use the desktop DC or write a screenshot to disk.
QImage gamePixels(HWND game, const QRect &area)
{
    const auto source = GetDC(game);
    if (!source) {
        return {};
    }
    const auto target = CreateCompatibleDC(source);
    const auto bitmap = CreateCompatibleBitmap(source, area.width(), area.height());
    QImage image;
    if (target && bitmap) {
        const auto old = SelectObject(target, bitmap);
        const bool copied = old && BitBlt(target, 0, 0, area.width(), area.height(), source, area.x(), area.y(), SRCCOPY);
        if (old) {
            SelectObject(target, old);
        }
        if (copied) {
            image = QImage(area.size(), QImage::Format_RGB32);
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = area.width();
            info.bmiHeader.biHeight = -area.height();
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            if (GetDIBits(target, bitmap, 0, area.height(), image.bits(), &info, DIB_RGB_COLORS) != area.height()) {
                image = {};
            }
        }
    }
    if (bitmap) {
        DeleteObject(bitmap);
    }
    if (target) {
        DeleteDC(target);
    }
    ReleaseDC(game, source);
    return image;
}

} // namespace

WindowsScreenReader::WindowsScreenReader(QQmlEngine &engine, ChatTranslation &translation)
    : engine_(engine), translation_(translation)
{
    repeat_.setInterval(1600);
    deadline_.setSingleShot(true);
    connect(&repeat_, &QTimer::timeout, this, [this] {
        if (general_ && !selector_->isVisible() && ocr_.state() == QProcess::NotRunning) {
            capture();
        }
    });
    connect(&deadline_, &QTimer::timeout, this, [this] { ocr_.kill(); });
    connect(&ocr_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            stop();
            setStatus(tr("OCR を起動できません。インストール先を確認してください。"));
        }
    });
    connect(&ocr_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus exit) {
        deadline_.stop();
        const auto output = ocr_.readAllStandardOutput();
        ocr_.readAllStandardError();
        if (canceled_) {
            return;
        }
        if (code || exit != QProcess::NormalExit || output.size() > 32768) {
            stop();
            setStatus(tr("読み取れませんでした。範囲を狭めてください。"));
            return;
        }
        const auto text = QString::fromUtf8(output).trimmed();
        if (general_) {
            for (auto event : rows_.update(text)) {
                static_cast<void>(translation_.appendReceivedChat(std::move(event)));
            }
            setStatus(tr("［一般］の行を読み取り中です。"));
        } else if (forFriend_) {
            // Do not put private text in the shared announcement preview or history.
            if (owner_) {
                owner_->setProperty("capturedText", text);
                owner_->setProperty("composerStatus", text.isEmpty() ? tr("文字を読み取れませんでした。") : QString{});
            }
            restoreOwner();
        } else {
            preview_ = text;
            emit previewChanged();
            restoreOwner();
            setStatus(text.isEmpty() ? tr("文字が見つかりません。範囲を選び直してください。")
                                     : tr("告知の本文だけを残して、翻訳するか選んでください。"));
        }
    });
}

WindowsScreenReader::~WindowsScreenReader()
{
    ocr_.disconnect(this);
    if (ocr_.state() != QProcess::NotRunning) {
        ocr_.kill();
        ocr_.waitForFinished(1000);
    }
    delete selector_;
}

void WindowsScreenReader::setStatus(const QString &message)
{
    status_ = message;
    emit changed();
}

void WindowsScreenReader::selectArea(QWindow *owner, bool general, bool forFriend)
{
    if (!owner || (forFriend && general) || (selector_ && selector_->isVisible()) || owner_) {
        return;
    }
    QList<HWND> games;
    EnumWindows(collectGame, reinterpret_cast<LPARAM>(&games));
    if (games.size() != 1) {
        setStatus(tr("Codex Anima のゲーム画面を1つ開いてください。"));
        return;
    }
    const auto bounds = clientBounds(games.first());
    QScreen *screen = nullptr;
    for (auto *candidate : QGuiApplication::screens()) {
        const auto geometry = candidate->geometry();
        if (QRect(geometry.topLeft(), geometry.size() * candidate->devicePixelRatio()).contains(bounds)) {
            screen = candidate;
            break;
        }
    }
    if (!screen) {
        setStatus(tr("ゲーム画面を1台のモニター内に収めてください。"));
        return;
    }
    if (!selector_) {
        QQmlComponent component(&engine_, QUrl(QStringLiteral("qrc:/cact/RegionSelector.qml")));
        selector_ = qobject_cast<QWindow *>(component.createWithInitialProperties(
            {{QStringLiteral("windowManager"), QVariant::fromValue(this)}}));
        if (!selector_) {
            setStatus(tr("範囲選択画面を開けません。"));
            return;
        }
    }
    if (reading() && (game_ != games.first() || bounds_.size() != bounds.size())) {
        stop();
    }
    if (ocr_.state() != QProcess::NotRunning) {
        canceled_ = true;
        ocr_.kill();
        deadline_.stop();
    }
    discardPreview();
    game_ = games.first();
    GetWindowThreadProcessId(game_, &pid_);
    bounds_ = bounds;
    general_ = general;
    forFriend_ = forFriend;
    owner_ = owner;
    if (forFriend_) {
        owner_->setProperty("composerStatus", tr("読み取りを完了できませんでした。範囲を選び直してください。"));
    }
    SetForegroundWindow(game_);
    owner->showMinimized();
    selector_->setScreen(screen);
    const auto origin = screen->geometry().topLeft();
    const auto ratio = screen->devicePixelRatio();
    selector_->setGeometry({origin + (bounds.topLeft() - origin) / ratio, bounds.size() / ratio});
    selector_->show();
    selector_->raise();
    selector_->setKeyboardGrabEnabled(true);
}

void WindowsScreenReader::restoreOwner()
{
    if (owner_) {
        owner_->showNormal();
        owner_->raise();
        owner_->requestActivate();
        owner_.clear();
    }
    general_ = reading();
    forFriend_ = false;
    area_ = generalArea_;
}

void WindowsScreenReader::cancelRegionSelection()
{
    selector_->setKeyboardGrabEnabled(false);
    selector_->hide();
    if (forFriend_ && owner_) {
        owner_->setProperty("composerStatus", tr("範囲選択をキャンセルしました。"));
    }
    restoreOwner();
    setStatus(tr("範囲選択をキャンセルしました。"));
}

void WindowsScreenReader::submitRegionSelection(const QRectF &logical)
{
    if (!selector_ || !selector_->isVisible()) {
        return;
    }
    const auto ratio = selector_->devicePixelRatio();
    area_ = QRectF(logical.topLeft() * ratio, logical.size() * ratio).toAlignedRect()
                .intersected(QRect(QPoint{}, bounds_.size()));
    if (area_.width() < 12 || area_.height() < 8 || area_.width() > 2560 || area_.height() > 768) {
        cancelRegionSelection();
        setStatus(tr("読みたい行だけを囲んでください（最大 2560 × 768）。"));
        return;
    }
    selector_->setKeyboardGrabEnabled(false);
    selector_->hide();
    SetForegroundWindow(game_);
    if (general_) {
        rows_.clear();
        generalArea_ = area_;
        repeat_.start();
        owner_.clear();
        setStatus(tr("一般チャットの読み取りを開始しました。"));
    }
    QTimer::singleShot(120, this, [this] {
        if (!selector_->isVisible() && (owner_ || reading())) {
            capture();
        }
    });
}

void WindowsScreenReader::capture()
{
    DWORD process = 0;
    GetWindowThreadProcessId(game_, &process);
    const auto current = clientBounds(game_);
    if (!pid_ || pid_ != process || !isCodexAnimaWindow(game_) || current.size() != bounds_.size() ||
        (!general_ && current != bounds_)) {
        stop();
        setStatus(tr("ゲーム画面が変わりました。読み取り範囲を選び直してください。"));
        return;
    }
    if (GetForegroundWindow() != game_ || IsIconic(game_) || ocr_.state() != QProcess::NotRunning) {
        restoreOwner();
        setStatus(tr("ゲームを前面にしてから読み取ってください。"));
        return;
    }
    auto image = gamePixels(game_, area_).convertToFormat(QImage::Format_Grayscale8);
    if (image.isNull() || GetForegroundWindow() != game_) {
        restoreOwner();
        setStatus(tr("ゲーム画面を読み取れませんでした。"));
        return;
    }
    image.invertPixels();
    if (area_.width() <= 1280 && area_.height() <= 384) {
        image = image.scaled(image.size() * 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
        stop();
        setStatus(tr("画像を処理できませんでした。"));
        return;
    }
    const QDir app(QCoreApplication::applicationDirPath());
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove(QStringLiteral("OPENAI_API_KEY"));
    environment.insert(QStringLiteral("OMP_THREAD_LIMIT"), QStringLiteral("2"));
    ocr_.setProcessEnvironment(environment);
    ocr_.setWorkingDirectory(app.path());
    canceled_ = false;
    deadline_.start(10000);
    ocr_.start(app.filePath(QStringLiteral("tesseract.exe")),
               {QStringLiteral("stdin"), QStringLiteral("stdout"), QStringLiteral("--tessdata-dir"),
                QStringLiteral("tessdata"), QStringLiteral("-l"), QStringLiteral("jpn+eng+kor+chi_tra"),
                QStringLiteral("--psm"), QStringLiteral("6")});
    ocr_.write(bytes);
    ocr_.closeWriteChannel();
}

void WindowsScreenReader::stop()
{
    repeat_.stop();
    deadline_.stop();
    canceled_ = true;
    if (ocr_.state() != QProcess::NotRunning) {
        ocr_.kill();
    }
    rows_.clear();
    restoreOwner();
    setStatus(tr("読み取りを停止しました。"));
}

void WindowsScreenReader::translateNotice(const QString &text)
{
    const auto event = screenNotice(text);
    if (!isScreenNotice(event)) {
        setStatus(tr("告知の本文を短くしてください。"));
        return;
    }
    static_cast<void>(translation_.appendReceivedChat(event));
    discardPreview();
    setStatus(tr("「運営アナウンス」に表示しました。"));
}

void WindowsScreenReader::discardPreview()
{
    preview_.clear();
    emit previewChanged();
}

} // namespace cact
