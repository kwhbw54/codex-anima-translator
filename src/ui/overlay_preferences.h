#pragma once

#include "chat_event.h"

#include <QColor>
#include <QRect>
#include <QSortFilterProxyModel>
#include <QVariantList>

#include <array>

namespace cact {

inline constexpr int OverlayChannelCount = static_cast<int>(ChatChannel::Mail);
inline constexpr quint32 AllOverlayChannels = (quint32{1} << OverlayChannelCount) - 1;

struct OverlaySettings {
    static constexpr int MinimumWidth = 320;
    static constexpr int MinimumHeight = 240;
    static constexpr int MaximumDimension = 8192;
    static constexpr int MinimumFontSize = 8;
    static constexpr int MaximumFontSize = 32;

    OverlaySettings();

    std::array<QColor, OverlayChannelCount> colors;
    quint32 visibleChannels = AllOverlayChannels;
    bool showOriginal = true;
    bool autoFollow = true;
    double backgroundOpacity = 0.0;
    bool messageBackground = false;
    QString fontFamily;
    int originalFontSize = 12;
    int translationFontSize = 12;
    QColor originalColor = QColor::fromRgb(0xf4f7fa);
    QColor translationColor = QColor::fromRgb(0xaee4d1);
    QRect geometry = {0, 0, 460, 440};
    bool hasPosition = false;
    bool alwaysOnTop = true;
};

[[nodiscard]] QList<OverlaySettings> readOverlaySettings(const QString &path);
[[nodiscard]] bool writeOverlaySettings(const QString &path, const QList<OverlaySettings> &settings);

class OverlayPreferences final : public QSortFilterProxyModel {
    Q_OBJECT
    Q_PROPERTY(QVariantList channels READ channels NOTIFY channelsChanged)
    Q_PROPERTY(bool showOriginal READ showOriginal WRITE setShowOriginal NOTIFY displayChanged)
    Q_PROPERTY(bool autoFollow READ autoFollow WRITE setAutoFollow NOTIFY autoFollowChanged)
    Q_PROPERTY(double backgroundOpacity READ backgroundOpacity WRITE setBackgroundOpacity NOTIFY displayChanged)
    Q_PROPERTY(bool messageBackground READ messageBackground WRITE setMessageBackground NOTIFY displayChanged)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY displayChanged)
    Q_PROPERTY(QString effectiveFontFamily READ effectiveFontFamily NOTIFY displayChanged)
    Q_PROPERTY(int originalFontSize READ originalFontSize WRITE setOriginalFontSize NOTIFY displayChanged)
    Q_PROPERTY(int translationFontSize READ translationFontSize WRITE setTranslationFontSize NOTIFY displayChanged)
    Q_PROPERTY(QColor originalColor READ originalColor WRITE setOriginalColor NOTIFY displayChanged)
    Q_PROPERTY(QColor translationColor READ translationColor WRITE setTranslationColor NOTIFY displayChanged)
    Q_PROPERTY(bool alwaysOnTop READ alwaysOnTop WRITE setAlwaysOnTop NOTIFY flagsChanged)
    Q_PROPERTY(bool editing READ editing WRITE setEditing NOTIFY editingChanged)
    Q_PROPERTY(bool moving READ moving WRITE setMoving NOTIFY movingChanged)
    Q_PROPERTY(bool historyMode READ historyMode WRITE setHistoryMode NOTIFY historyModeChanged)

public:
    explicit OverlayPreferences(OverlaySettings settings);

    [[nodiscard]] const OverlaySettings &settings() const { return settings_; }
    [[nodiscard]] QVariantList channels() const;
    [[nodiscard]] bool showOriginal() const { return settings_.showOriginal; }
    [[nodiscard]] bool autoFollow() const { return settings_.autoFollow; }
    [[nodiscard]] double backgroundOpacity() const { return settings_.backgroundOpacity; }
    [[nodiscard]] bool messageBackground() const { return settings_.messageBackground; }
    [[nodiscard]] QString fontFamily() const { return settings_.fontFamily; }
    [[nodiscard]] QString effectiveFontFamily() const;
    [[nodiscard]] int originalFontSize() const { return settings_.originalFontSize; }
    [[nodiscard]] int translationFontSize() const { return settings_.translationFontSize; }
    [[nodiscard]] QColor originalColor() const { return settings_.originalColor; }
    [[nodiscard]] QColor translationColor() const { return settings_.translationColor; }
    [[nodiscard]] bool alwaysOnTop() const { return settings_.alwaysOnTop; }
    [[nodiscard]] bool editing() const { return editing_; }
    [[nodiscard]] bool moving() const { return moving_; }
    [[nodiscard]] bool historyMode() const { return historyMode_; }

    void setShowOriginal(bool value);
    void setAutoFollow(bool value);
    void setBackgroundOpacity(double value);
    void setMessageBackground(bool value);
    void setFontFamily(const QString &value);
    void setOriginalFontSize(int value);
    void setTranslationFontSize(int value);
    void setOriginalColor(const QColor &value);
    void setTranslationColor(const QColor &value);
    void setAlwaysOnTop(bool value);
    void setEditing(bool value);
    void setMoving(bool value);
    void setHistoryMode(bool value);
    Q_INVOKABLE void setChannelVisible(int channel, bool visible);
    Q_INVOKABLE void setChannelColor(int channel, const QColor &color);

signals:
    void channelsChanged();
    void displayChanged();
    void autoFollowChanged();
    void flagsChanged();
    void editingChanged();
    void movingChanged();
    void historyModeChanged();

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override;

private:
    template<class T>
    void change(T &field, const T &value, void (OverlayPreferences::*notify)())
    {
        if (field != value) {
            field = value;
            emit (this->*notify)();
        }
    }

    OverlaySettings settings_;
    bool editing_ = false;
    bool moving_ = false;
    bool historyMode_ = false;
};

} // namespace cact
