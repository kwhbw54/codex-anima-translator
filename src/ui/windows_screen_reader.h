#pragma once

#include "public_screen.h"

#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QWindow>
#include <qt_windows.h>

class QQmlEngine;

namespace cact {
class ChatTranslation;

class WindowsScreenReader final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool reading READ reading NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString preview READ preview NOTIFY previewChanged)

public:
    WindowsScreenReader(QQmlEngine &engine, ChatTranslation &translation);
    ~WindowsScreenReader() override;
    bool reading() const { return repeat_.isActive(); }
    QString status() const { return status_; }
    QString preview() const { return preview_; }
    Q_INVOKABLE void selectArea(QWindow *owner, bool general, bool forFriend = false);
    Q_INVOKABLE void cancelRegionSelection();
    Q_INVOKABLE void submitRegionSelection(const QRectF &logical);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void translateNotice(const QString &text);
    Q_INVOKABLE void discardPreview();

signals:
    void changed();
    void previewChanged();

private:
    void capture();
    void setStatus(const QString &message);
    void restoreOwner();
    QQmlEngine &engine_;
    ChatTranslation &translation_;
    QPointer<QWindow> owner_;
    QWindow *selector_ = nullptr;
    HWND game_ = nullptr;
    DWORD pid_ = 0;
    QRect bounds_;
    QRect area_;
    QRect generalArea_;
    bool general_ = false;
    bool forFriend_ = false;
    bool canceled_ = false;
    QTimer repeat_;
    QTimer deadline_;
    QProcess ocr_;
    GeneralScreenRows rows_;
    QString status_;
    QString preview_;
};

} // namespace cact
