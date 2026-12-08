#include "overlay_preferences.h"

#include "chat_history.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <utility>

namespace cact {
namespace {

struct Channel {
    const char *key;
    const char *label;
    QRgb color;
};

constexpr std::array<Channel, OverlayChannelCount> Channels{{
    {"unknown", QT_TRANSLATE_NOOP("OverlayChannels", "未識別"), 0xff888888},
    {"normal", QT_TRANSLATE_NOOP("OverlayChannels", "一般"), 0xffeeeeee},
    {"shout", QT_TRANSLATE_NOOP("OverlayChannels", "叫ぶ"), 0xffc83b40},
    {"world", QT_TRANSLATE_NOOP("OverlayChannels", "全体"), 0xffffcc33},
    {"party", QT_TRANSLATE_NOOP("OverlayChannels", "パーティー"), 0xff5299cb},
    {"guild", QT_TRANSLATE_NOOP("OverlayChannels", "ギルド"), 0xff65dc65},
    {"whisper", QT_TRANSLATE_NOOP("OverlayChannels", "ささやき"), 0xffeeeeee},
    {"private", QT_TRANSLATE_NOOP("OverlayChannels", "個人チャット"), 0xffeeeeee},
    {"anima", QT_TRANSLATE_NOOP("OverlayChannels", "アニマ"), 0xffeeeeee},
    {"system", QT_TRANSLATE_NOOP("OverlayChannels", "システム"), 0xffffef35},
    {"announcement", QT_TRANSLATE_NOOP("OverlayChannels", "運営アナウンス"), 0xffeeeeee},
}};

constexpr int SchemaVersion = 1;
constexpr qint64 MaxSettingsBytes = 2 * 1024 * 1024;
constexpr int MaxFontFamilyUnits = 128;
constexpr int MaxPosition = 65536;

bool isOverlayChannel(int channel)
{
    return channel >= 0 && channel < OverlayChannelCount;
}

OverlaySettings parseWindow(const QJsonObject &value)
{
    OverlaySettings settings;
    const auto channels = value[QStringLiteral("channels")].toObject();
    for (int i = 0; i < OverlayChannelCount; ++i) {
        const auto channel = channels[QString::fromLatin1(Channels[i].key)].toObject();
        if (!channel[QStringLiteral("visible")].toBool(true)) {
            settings.visibleChannels &= ~(quint32{1} << i);
        }
        const QColor color(channel[QStringLiteral("color")].toString());
        if (color.isValid()) {
            settings.colors[i] = QColor::fromRgb(color.rgb());
        }
    }
    settings.showOriginal = value[QStringLiteral("showOriginal")].toBool(settings.showOriginal);
    settings.autoFollow = value[QStringLiteral("autoFollow")].toBool(settings.autoFollow);
    settings.backgroundOpacity = std::clamp(value[QStringLiteral("backgroundOpacity")].toDouble(1.0),
                                             OverlaySettings::MinimumOpacity, 1.0);
    settings.fontFamily = value[QStringLiteral("fontFamily")].toString().left(MaxFontFamilyUnits);
    settings.fontSize = std::clamp(value[QStringLiteral("fontSize")].toInt(settings.fontSize),
                                   OverlaySettings::MinimumFontSize, OverlaySettings::MaximumFontSize);
    const auto geometry = value[QStringLiteral("geometry")].toObject();
    const int x = std::clamp(geometry[QStringLiteral("x")].toInt(0), -MaxPosition, MaxPosition);
    const int y = std::clamp(geometry[QStringLiteral("y")].toInt(0), -MaxPosition, MaxPosition);
    const int width = std::clamp(geometry[QStringLiteral("width")].toInt(settings.geometry.width()),
                                 OverlaySettings::MinimumWidth, OverlaySettings::MaximumDimension);
    const int height = std::clamp(geometry[QStringLiteral("height")].toInt(settings.geometry.height()),
                                  OverlaySettings::MinimumHeight, OverlaySettings::MaximumDimension);
    settings.geometry = QRect(x, y, width, height);
    settings.hasPosition = geometry[QStringLiteral("hasPosition")].toBool(false);
    settings.alwaysOnTop = value[QStringLiteral("alwaysOnTop")].toBool(settings.alwaysOnTop);
    settings.positionLocked = value[QStringLiteral("positionLocked")].toBool(false);
    settings.clickThrough = value[QStringLiteral("clickThrough")].toBool(false);
    return settings;
}

QJsonObject serializeWindow(const OverlaySettings &settings)
{
    QJsonObject channels;
    for (int i = 0; i < OverlayChannelCount; ++i) {
        channels[QString::fromLatin1(Channels[i].key)] = QJsonObject{
            {QStringLiteral("visible"), (settings.visibleChannels & (quint32{1} << i)) != 0},
            {QStringLiteral("color"), settings.colors[i].name()},
        };
    }
    const QJsonObject geometry{
        {QStringLiteral("x"), settings.geometry.x()},
        {QStringLiteral("y"), settings.geometry.y()},
        {QStringLiteral("width"), settings.geometry.width()},
        {QStringLiteral("height"), settings.geometry.height()},
        {QStringLiteral("hasPosition"), settings.hasPosition},
    };
    return {
        {QStringLiteral("channels"), channels},
        {QStringLiteral("showOriginal"), settings.showOriginal},
        {QStringLiteral("autoFollow"), settings.autoFollow},
        {QStringLiteral("backgroundOpacity"), settings.backgroundOpacity},
        {QStringLiteral("fontFamily"), settings.fontFamily},
        {QStringLiteral("fontSize"), settings.fontSize},
        {QStringLiteral("geometry"), geometry},
        {QStringLiteral("alwaysOnTop"), settings.alwaysOnTop},
        {QStringLiteral("positionLocked"), settings.positionLocked},
        {QStringLiteral("clickThrough"), settings.clickThrough},
    };
}

} // namespace

OverlaySettings::OverlaySettings()
{
    for (int i = 0; i < OverlayChannelCount; ++i) {
        colors[i] = QColor::fromRgb(Channels[i].color);
    }
}

QList<OverlaySettings> readOverlaySettings(const QString &path)
{
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const auto bytes = file.read(MaxSettingsBytes + 1);
    if (bytes.size() > MaxSettingsBytes) {
        return {};
    }
    const auto document = QJsonDocument::fromJson(bytes);
    if (!document.isObject()) {
        return {};
    }
    const auto root = document.object();
    if (root[QStringLiteral("version")].toInt() != SchemaVersion) {
        return {};
    }
    QList<OverlaySettings> settings;
    const auto windows = root[QStringLiteral("windows")].toArray();
    for (const auto &window : windows) {
        if (window.isObject()) {
            settings.append(parseWindow(window.toObject()));
        }
    }
    return settings;
}

bool writeOverlaySettings(const QString &path, const QList<OverlaySettings> &settings)
{
    QJsonArray windows;
    for (const auto &window : settings) {
        windows.append(serializeWindow(window));
    }
    const QJsonObject root{
        {QStringLiteral("version"), SchemaVersion},
        {QStringLiteral("windows"), windows},
    };
    const auto bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (bytes.size() > MaxSettingsBytes || !QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

OverlayPreferences::OverlayPreferences(OverlaySettings settings)
    : settings_(std::move(settings))
{
}

QVariantList OverlayPreferences::channels() const
{
    QVariantList result;
    result.reserve(OverlayChannelCount);
    for (int i = 0; i < OverlayChannelCount; ++i) {
        result.append(QVariantMap{
            {QStringLiteral("label"), QCoreApplication::translate("OverlayChannels", Channels[i].label)},
            {QStringLiteral("color"), settings_.colors[i]},
            {QStringLiteral("visible"), (settings_.visibleChannels & (quint32{1} << i)) != 0},
        });
    }
    return result;
}

QString OverlayPreferences::effectiveFontFamily() const
{
    return settings_.fontFamily.isEmpty() ? QGuiApplication::font().family() : settings_.fontFamily;
}

void OverlayPreferences::setShowOriginal(bool value)
{
    change(settings_.showOriginal, value, &OverlayPreferences::displayChanged);
}

void OverlayPreferences::setAutoFollow(bool value)
{
    change(settings_.autoFollow, value, &OverlayPreferences::autoFollowChanged);
}

void OverlayPreferences::setBackgroundOpacity(double value)
{
    if (std::isfinite(value)) {
        const auto normalized = std::clamp(value, OverlaySettings::MinimumOpacity, 1.0);
        change(settings_.backgroundOpacity, normalized, &OverlayPreferences::displayChanged);
    }
}

void OverlayPreferences::setFontFamily(const QString &value)
{
    change(settings_.fontFamily, value.left(MaxFontFamilyUnits), &OverlayPreferences::displayChanged);
}

void OverlayPreferences::setFontSize(int value)
{
    const int normalized = std::clamp(value, OverlaySettings::MinimumFontSize, OverlaySettings::MaximumFontSize);
    change(settings_.fontSize, normalized, &OverlayPreferences::displayChanged);
}

void OverlayPreferences::setAlwaysOnTop(bool value)
{
    change(settings_.alwaysOnTop, value, &OverlayPreferences::flagsChanged);
}

void OverlayPreferences::setPositionLocked(bool value)
{
    change(settings_.positionLocked, value, &OverlayPreferences::flagsChanged);
}

void OverlayPreferences::setClickThrough(bool value)
{
    change(settings_.clickThrough, value, &OverlayPreferences::flagsChanged);
}

void OverlayPreferences::setChannelVisible(int channel, bool visible)
{
    if (!isOverlayChannel(channel)) {
        return;
    }
    const quint32 bit = quint32{1} << channel;
    const auto current = settings_.visibleChannels;
    const auto updated = visible ? current | bit : current & ~bit;
    if (current != updated) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        beginFilterChange();
        settings_.visibleChannels = updated;
        endFilterChange(Direction::Rows);
#else
        settings_.visibleChannels = updated;
        invalidateFilter();
#endif
        emit channelsChanged();
    }
}

void OverlayPreferences::setChannelColor(int channel, const QColor &color)
{
    if (isOverlayChannel(channel) && color.isValid()) {
        change(settings_.colors[channel], QColor::fromRgb(color.rgb()), &OverlayPreferences::channelsChanged);
    }
}

bool OverlayPreferences::filterAcceptsRow(int row, const QModelIndex &parent) const
{
    const auto index = sourceModel()->index(row, 0, parent);
    const auto kind = static_cast<MessageKind>(index.data(ChatHistory::KindRole).toInt());
    const int channel = index.data(ChatHistory::ChannelRole).toInt();
    return kind != MessageKind::Mail && isOverlayChannel(channel) &&
           (settings_.visibleChannels & (quint32{1} << channel)) != 0;
}

} // namespace cact
