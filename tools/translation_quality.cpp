#include "ollama_translation.h"
#include "translation_quantity.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>

#include <chrono>
#include <cstdio>
#include <utility>

namespace {

using cact::OllamaTranslationBackend;
using cact::QuantityCheck;
using cact::TranslationLanguage;

struct Check {
    QString label;
    QRegularExpression expected;
};

struct Case {
    QString id;
    cact::TranslationRequest request;
    QString reference;
    QList<Check> checks;
};

QStringList missedChecks(const Case &sample, const QString &text)
{
    const auto normalized = text.normalized(QString::NormalizationForm_KC);
    QStringList missing;
    for (const auto &check : sample.checks) {
        if (!check.expected.match(normalized).hasMatch()) {
            missing.append(check.label);
        }
    }
    return missing;
}

QString quantityLabel(QuantityCheck check)
{
    switch (check) {
    case QuantityCheck::Preserved:
        return QStringLiteral("preserved");
    case QuantityCheck::Mismatch:
        return QStringLiteral("mismatch");
    case QuantityCheck::Unverifiable:
        return QStringLiteral("unverifiable");
    }
    return QStringLiteral("unverifiable");
}

QList<Case> loadCases()
{
    QFile file(QStringLiteral(":/cact/eval/translation_quality.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const auto document = QJsonDocument::fromJson(file.readAll());
    if (!document.isArray()) {
        return {};
    }
    QList<Case> cases;
    QSet<QString> ids;
    const auto entries = document.array();
    for (const auto &entry : entries) {
        const auto data = entry.toObject();
        const auto language = data.value(QStringLiteral("lang")).toString();
        if (language != QStringLiteral("en") && language != QStringLiteral("ko")) {
            return {};
        }
        const auto source = language == QStringLiteral("en") ? TranslationLanguage::English : TranslationLanguage::Korean;
        Case sample{data.value(QStringLiteral("id")).toString(),
                    {data.value(QStringLiteral("source")).toString(), source, TranslationLanguage::Japanese},
                    data.value(QStringLiteral("reference")).toString(), {}};
        const auto specs = data.value(QStringLiteral("checks")).toObject();
        for (auto it = specs.constBegin(); it != specs.constEnd(); ++it) {
            const QRegularExpression pattern(it.value().toString());
            if (!pattern.isValid() || pattern.pattern().isEmpty()) {
                return {};
            }
            sample.checks.append({it.key(), pattern});
        }
        const auto knownErrors = data.value(QStringLiteral("known_errors")).toArray();
        if (sample.id.isEmpty() || ids.contains(sample.id) || sample.request.text.isEmpty() ||
            sample.request.text.toUtf8().size() > OllamaTranslationBackend::MaxRequestBytes ||
            sample.reference.isEmpty() || sample.checks.isEmpty() || knownErrors.isEmpty() ||
            !missedChecks(sample, sample.reference).isEmpty() ||
            cact::checkTranslationQuantities(sample.request.text, sample.request.source, sample.reference) !=
                QuantityCheck::Preserved) {
            return {};
        }
        for (const auto &error : knownErrors) {
            if (!error.isString() || error.toString().isEmpty() || missedChecks(sample, error.toString()).isEmpty()) {
                return {};
            }
        }
        ids.insert(sample.id);
        cases.append(std::move(sample));
    }
    return cases;
}

struct Result {
    QString translated;
    bool succeeded = false;
    qint64 elapsedMs = 0;
};

Result translate(OllamaTranslationBackend &backend, const cact::TranslationRequest &request,
                 std::chrono::milliseconds timeout)
{
    QEventLoop loop;
    bool finished = false;
    Result result;
    const auto id = backend.reserveRequestId();
    QElapsedTimer elapsed;
    elapsed.start();
    QObject::connect(&backend, &cact::TranslationBackend::finished, &loop,
                     [&](quint64 completed, const QString &text, bool succeeded) {
        if (completed == id) {
            result = {text, succeeded, elapsed.elapsed()};
            finished = true;
            loop.quit();
        }
    });
    backend.submit(id, request);
    if (!finished) {
        QTimer::singleShot(timeout + std::chrono::seconds(1), &loop, &QEventLoop::quit);
        loop.exec();
    }
    return result;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Score the built-in synthetic CACT translation examples."));
    parser.addHelpOption();
    const QCommandLineOption model(QStringLiteral("ollama-model"), QStringLiteral("Local model to evaluate."),
                                   QStringLiteral("name"));
    const QCommandLineOption port(QStringLiteral("ollama-port"), QStringLiteral("Local HTTP port."),
                                  QStringLiteral("port"), QString::number(OllamaTranslationBackend::DefaultPort));
    const QCommandLineOption dictionary(QStringLiteral("dictionary"), QStringLiteral("CACT SQLite dictionary."),
                                        QStringLiteral("file"));
    parser.addOptions({model, port, dictionary});
    parser.process(app);

    const auto cases = loadCases();
    if (cases.isEmpty()) {
        std::fputs("The synthetic fixture cases or checks are invalid.\n", stderr);
        return 2;
    }
    QTextStream out(stdout);
    if (!parser.isSet(model)) {
        out << "Validated " << cases.size() << " synthetic quality cases.\n";
        return 0;
    }

    const auto modelName = parser.value(model);
    const auto localPort = parser.value(port).toUShort();
    if (!OllamaTranslationBackend::isLocalModelName(modelName) || localPort == 0) {
        std::fputs("Specify a local Ollama model and valid port.\n", stderr);
        return 2;
    }
    cact::TermDictionary terms;
    if (parser.isSet(dictionary)) {
        auto loaded = cact::TermDictionary::load(parser.value(dictionary));
        if (!loaded) {
            std::fputs("The requested CACT dictionary is unavailable.\n", stderr);
            return 2;
        }
        terms = std::move(*loaded);
    }

    constexpr auto timeout = OllamaTranslationBackend::DefaultTimeout;
    OllamaTranslationBackend backend(modelName, localPort, timeout, std::move(terms));
    int completed = 0;
    int passed = 0;
    for (const auto &sample : cases) {
        const auto result = translate(backend, sample.request, timeout);
        auto missing = missedChecks(sample, result.translated);
        auto quantity = QStringLiteral("not_checked");
        if (result.succeeded) {
            const auto check = cact::checkTranslationQuantities(sample.request.text, sample.request.source,
                                                               result.translated);
            quantity = quantityLabel(check);
            if (check != QuantityCheck::Preserved) {
                missing.append(QStringLiteral("quantity_guard"));
            }
        }
        completed += result.succeeded;
        passed += result.succeeded && missing.isEmpty();
        const QJsonObject row{{QStringLiteral("case"), sample.id},
                              {QStringLiteral("completed"), result.succeeded},
                              {QStringLiteral("elapsed_ms"), result.elapsedMs},
                              {QStringLiteral("translation"), result.translated},
                              {QStringLiteral("quantity_guard"), quantity},
                              {QStringLiteral("missing"), QJsonArray::fromStringList(missing)}};
        out << QJsonDocument(row).toJson(QJsonDocument::Compact) << '\n';
    }
    out << "Required checks passed in " << passed << '/' << cases.size() << " cases.\n";
    if (completed != cases.size()) {
        return 2;
    }
    return passed == completed ? 0 : 1;
}
