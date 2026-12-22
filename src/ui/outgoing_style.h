#pragma once

#include <QObject>
#include <QStringList>

namespace cact {

// One active profile shared by all overlay windows. Never store a draft here.
class OutgoingStyle final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString serviceName READ serviceName NOTIFY changed)
    Q_PROPERTY(QString path READ path NOTIFY changed)
    Q_PROPERTY(QStringList tones READ tones CONSTANT)
    Q_PROPERTY(QStringList voices READ voices CONSTANT)
    Q_PROPERTY(int tone READ tone NOTIFY changed)
    Q_PROPERTY(int voice READ voice NOTIFY changed)
    Q_PROPERTY(QString notes READ notes NOTIFY changed)
    Q_PROPERTY(QString warning READ warning NOTIFY changed)
    Q_PROPERTY(int noteLimit READ noteLimit CONSTANT)

public:
    enum class Service { Ollama, ChatGpt, OpenAiApi, Gemini, LlamaCpp, Strata };
    void select(const QString &profileDirectory, Service service);
    QString serviceName() const;
    QString path() const { return path_; }
    QStringList tones() const;
    QStringList voices() const;
    int tone() const { return tone_; }
    int voice() const { return voice_; }
    QString notes() const { return notes_; }
    QString warning() const { return warning_; }
    int noteLimit() const { return 240; }
    QString instructions() const;

    Q_INVOKABLE QString save(int tone, int voice, const QString &notes);
    Q_INVOKABLE void reload();

signals:
    void changed();

private:
    bool readProfile();
    Service service_ = Service::Ollama;
    QString path_;
    int tone_ = 0;
    int voice_ = 0;
    QString notes_;
    QString warning_;
};

} // namespace cact
