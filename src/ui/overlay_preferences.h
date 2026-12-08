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
    static constexpr int MinimumFontSize = 10;
    static constexpr int MaximumFontSize = 36;
    static constexpr double MinimumOpacity = 0.2;

    OverlaySettings();

    std::array<QColor, OverlayChannelCount> colors;
    quint32 visibleChannels = AllOverlayChannels;
    bool showOriginal = true;
    bool autoFollow = true;
    double backgroundOpacity = 1.0;
    QString fontFamily;
    int fontSize = 16;
    QRect geometry = {0, 0, 460, 440};
    bool hasPosition = false;
    bool alwaysOnTop = true;
    bool positionLocked = false;
    bool clickThrough = false;
};

[[nodiscard]] QList<OverlaySettings> readOverlaySettings(const QString &path);
[[nodiscard]] bool writeOverlaySettings(const QString &path, const QList<OverlaySettings> &settings);

class OverlayPreferences final : public QSortFilterProxyModel {
    Q_OBJECT
    Q_PROPERTY(QVariantList channels READ channels NOTIFY channelsChanged)
    Q_PROPERTY(bool showOriginal READ showOriginal WRITE setShowOriginal NOTIFY displayChanged)
    Q_PROPERTY(bool autoFollow READ autoFollow WRITE setAutoFollow NOTIFY autoFollowChanged)
    Q_PROPERTY(double backgroundOpacity READ backgroundOpacity WRITE setBackgroundOpacity NOTIFY displayChanged)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY displayChanged)
    Q_PROPERTY(QString effectiveFontFamily READ effectiveFontFamily NOTIFY displayChanged)
    Q_PROPERTY(int fontSize READ fontSize WRITE setFontSize NOTIFY displayChanged)
    Q_PROPERTY(bool alwaysOnTop READ alwaysOnTop WRITE setAlwaysOnTop NOTIFY flagsChanged)
    Q_PROPERTY(bool positionLocked READ positionLocked WRITE setPositionLocked NOTIFY flagsChanged)
    Q_PROPERTY(bool clickThrough READ clickThrough WRITE setClickThrough NOTIFY flagsChanged)

public:
    explicit OverlayPreferences(OverlaySettings settings);

    [[nodiscard]] const OverlaySettings &settings() const { return settings_; }
    [[nodiscard]] QVariantList channels() const;
    [[nodiscard]] bool showOriginal() const { return settings_.showOriginal; }
    [[nodiscard]] bool autoFollow() const { return settings_.autoFollow; }
    [[nodiscard]] double backgroundOpacity() const { return settings_.backgroundOpacity; }
    [[nodiscard]] QString fontFamily() const { return settings_.fontFamily; }
    [[nodiscard]] QString effectiveFontFamily() const;
    [[nodiscard]] int fontSize() const { return settings_.fontSize; }
    [[nodiscard]] bool alwaysOnTop() const { return settings_.alwaysOnTop; }
    [[nodiscard]] bool positionLocked() const { return settings_.positionLocked; }
    [[nodiscard]] bool clickThrough() const { return settings_.clickThrough; }

    void setShowOriginal(bool value);
    void setAutoFollow(bool value);
    void setBackgroundOpacity(double value);
    void setFontFamily(const QString &value);
    void setFontSize(int value);
    void setAlwaysOnTop(bool value);
    void setPositionLocked(bool value);
    void setClickThrough(bool value);
    Q_INVOKABLE void setChannelVisible(int channel, bool visible);
    Q_INVOKABLE void setChannelColor(int channel, const QColor &color);

signals:
    void channelsChanged();
    void displayChanged();
    void autoFollowChanged();
    void flagsChanged();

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
};

} // namespace cact
