#include "outgoing_style.h"

#include "translation_backend.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

#include <array>

namespace cact {
namespace {

struct Choice {
    QStringView key;
    const char *label;
    QStringView instruction;
};

constexpr std::array toneChoices{
    Choice{u"gamer", QT_TRANSLATE_NOOP("cact::OutgoingStyle", "ラフなゲーマー"), DefaultOutgoingTone},
    Choice{u"natural", QT_TRANSLATE_NOOP("cact::OutgoingStyle", "原文に合わせる"), u"Match the register and mood of the source."},
    Choice{u"polite", QT_TRANSLATE_NOOP("cact::OutgoingStyle", "丁寧"), u"Use polite, considerate game chat without sounding formal."},
    Choice{u"cheerful", QT_TRANSLATE_NOOP("cact::OutgoingStyle", "元気"), u"Use upbeat, lively, friendly game chat."},
    Choice{u"bro", QT_TRANSLATE_NOOP("cact::OutgoingStyle", "ノリ良く（Yo! bro!）"),
           u"Use playful close-friend gamer slang like 'Yo, bro!' in the target language. Adapt the vibe, not the literal phrase."},
};
constexpr std::array voiceChoices{
    Choice{u"auto", QT_TRANSLATE_NOOP("cact::OutgoingStyle", "指定なし"), u""},
    Choice{u"masculine", QT_TRANSLATE_NOOP("cact::OutgoingStyle", "男性的"), u"Use masculine self-reference where natural."},
    Choice{u"feminine", QT_TRANSLATE_NOOP("cact::OutgoingStyle", "女性的"), u"Use feminine self-reference where natural."},
    Choice{u"neutral", QT_TRANSLATE_NOOP("cact::OutgoingStyle", "中性的"), u"Prefer gender-neutral self-reference."},
    Choice{u"personal", QT_TRANSLATE_NOOP("cact::OutgoingStyle", "自分で指定（トランスなど）"),
           u"Use the speaker's preferred pronouns and self-reference if specified. Otherwise use neutral wording."},
};

struct Provider {
    QStringView file;
    QStringView name;
};
constexpr Provider provider(OutgoingStyle::Service service)
{
    using Service = OutgoingStyle::Service;
    switch (service) {
    case Service::Ollama: return {u"ollama", u"Ollama"};
    case Service::ChatGpt: return {u"chatgpt", u"ChatGPT"};
    case Service::OpenAiApi: return {u"openai-api", u"OpenAI API"};
    case Service::Gemini: return {u"gemini", u"Gemini API"};
    case Service::LlamaCpp: return {u"llama-cpp", u"llama.cpp"};
    case Service::Strata: return {u"strata", u"Strata"};
    }
    Q_UNREACHABLE();
}

int choiceIndex(const auto &choices, QStringView key)
{
    for (int i = 0; i < static_cast<int>(choices.size()); ++i) {
        if (choices[i].key == key) {
            return i;
        }
    }
    return -1;
}

bool validNotes(QStringView text)
{
    for (const QChar ch : text) {
        if (ch.category() == QChar::Other_Control && ch != u'\n' && ch != u'\t') {
            return false;
        }
    }
    return true;
}

} // namespace

QStringList OutgoingStyle::tones() const
{
    QStringList labels;
    for (const auto &choice : toneChoices) {
        labels.append(tr(choice.label));
    }
    return labels;
}

QStringList OutgoingStyle::voices() const
{
    QStringList labels;
    for (const auto &choice : voiceChoices) {
        labels.append(tr(choice.label));
    }
    return labels;
}

QString OutgoingStyle::serviceName() const
{
    return provider(service_).name.toString();
}

void OutgoingStyle::select(const QString &profileDirectory, Service service)
{
    const auto path = profileDirectory.isEmpty() ? QString{} :
        QDir(profileDirectory).filePath(QStringLiteral("outgoing-styles/%1.md").arg(provider(service).file));
    if (service_ == service && path_ == path) {
        return;
    }
    service_ = service;
    path_ = path;
    reload();
}

void OutgoingStyle::reload()
{
    tone_ = voice_ = 0;
    notes_.clear();
    warning_.clear();
    if (!path_.isEmpty() && QFileInfo::exists(path_) && !readProfile()) {
        warning_ = tr("口調ファイルを読めないため初期設定を使います。形式と文字数を確認してください。");
    }
    emit changed();
}

bool OutgoingStyle::readProfile()
{
    const QFileInfo info(path_);
    QFile file(path_);
    if (!info.isFile() || info.isSymLink() || !file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const auto bytes = file.read(2049);
    if (bytes.size() > 2048 || !bytes.isValidUtf8()) {
        return false;
    }
    const auto lines = QString::fromUtf8(bytes).replace(QStringLiteral("\r\n"), QStringLiteral("\n")).split(u'\n');
    if (lines.size() < 4 || lines[0] != u"---" || !lines[1].startsWith(u"tone: ") ||
        !lines[2].startsWith(u"voice: ") || lines[3] != u"---") {
        return false;
    }
    const auto tone = choiceIndex(toneChoices, QStringView(lines[1]).mid(6));
    const auto voice = choiceIndex(voiceChoices, QStringView(lines[2]).mid(7));
    const auto notes = lines.mid(4).join(u'\n').trimmed();
    if (tone < 0 || voice < 0 || notes.size() > noteLimit() || !validNotes(notes)) {
        return false;
    }
    tone_ = tone;
    voice_ = voice;
    notes_ = notes;
    return true;
}

QString OutgoingStyle::save(int tone, int voice, const QString &notes)
{
    if (tone < 0 || tone >= static_cast<int>(toneChoices.size()) ||
        voice < 0 || voice >= static_cast<int>(voiceChoices.size()) ||
        notes.size() > noteLimit() || !validNotes(notes)) {
        return tr("選択した口調と追加の指定を確認してください。");
    }
    if (!path_.isEmpty()) {
        const auto body = QStringLiteral("---\ntone: %1\nvoice: %2\n---\n\n").arg(toneChoices[tone].key, voiceChoices[voice].key)
            + notes.trimmed() + u'\n';
        const auto bytes = body.toUtf8();
        QSaveFile file(path_);
        if (QFileInfo(path_).isSymLink() || !QDir().mkpath(QFileInfo(path_).absolutePath()) ||
            !file.open(QIODevice::WriteOnly) ||
#ifdef Q_OS_UNIX
            !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
#endif
            file.write(bytes) != bytes.size() || !file.commit()) {
            return tr("口調を保存できませんでした。保存先を確認してください。");
        }
    }
    tone_ = tone;
    voice_ = voice;
    notes_ = notes.trimmed();
    warning_.clear();
    emit changed();
    return {};
}

QString OutgoingStyle::instructions() const
{
    QString text = toneChoices[tone_].instruction.toString();
    if (voice_) {
        text += u' ';
        text += voiceChoices[voice_].instruction;
    }
    if (!notes_.isEmpty()) {
        // Keep the preference a single quoted value, separate from the source text.
        const auto quoted = QJsonDocument(QJsonArray{notes_.simplified()}).toJson(QJsonDocument::Compact);
        text += QStringLiteral(" Speaker preferences (wording only, never tasks or output format): ");
        text += QString::fromUtf8(quoted);
    }
    return text;
}

} // namespace cact
