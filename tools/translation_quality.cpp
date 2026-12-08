#include "ollama_translation.h"
#include "translation_quantity.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>
#include <QTimer>

#include <chrono>
#include <cstdio>
#include <utility>

namespace {

using cact::OllamaTranslationBackend;
using cact::QuantityCheck;
using cact::TranslationLanguage;

constexpr qint64 MaxFixtureBytes = 256 * 1024;
constexpr qsizetype MaxCases = 64;
constexpr qsizetype MaxChecksPerCase = 16;
constexpr qsizetype MaxPatternUnits = 512;

struct Check {
    QString label;
    QRegularExpression expected;
};

struct Case {
    QString id;
    cact::TranslationRequest request;
    QString reference;
    QList<Check> checks;
    qsizetype hintCount = 0;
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

bool rejectsKnownError(const Case &sample, const QJsonValue &error)
{
    if (error.isString()) {
        const auto text = error.toString();
        return !text.isEmpty() && !missedChecks(sample, text).isEmpty();
    }
    const auto example = error.toObject();
    const auto text = example.value(QStringLiteral("text")).toString();
    const auto label = example.value(QStringLiteral("misses")).toString();
    return !text.isEmpty() && !label.isEmpty() && missedChecks(sample, text).contains(label);
}

QJsonObject semanticMetrics(const Case &sample, const QStringList &missing, bool completed)
{
    QJsonObject metrics;
    for (const auto &check : sample.checks) {
        if (check.label == u"polarity" || check.label == u"action" || check.label == u"target") {
            metrics.insert(check.label, completed ? QJsonValue(!missing.contains(check.label))
                                                  : QJsonValue(QJsonValue::Null));
        }
    }
    return metrics;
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

QList<Case> loadCases(const QString &path)
{
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const auto bytes = file.read(MaxFixtureBytes + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > MaxFixtureBytes) {
        return {};
    }
    const auto document = QJsonDocument::fromJson(bytes);
    if (!document.isArray()) {
        return {};
    }
    QList<Case> cases;
    QSet<QString> ids;
    const auto entries = document.array();
    if (entries.size() > MaxCases) {
        return {};
    }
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
        if (specs.size() > MaxChecksPerCase) {
            return {};
        }
        for (auto it = specs.constBegin(); it != specs.constEnd(); ++it) {
            const auto expected = it.value().toString();
            if (expected.isEmpty() || expected.size() > MaxPatternUnits) {
                return {};
            }
            const QRegularExpression pattern(expected);
            if (!pattern.isValid()) {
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
            if (!rejectsKnownError(sample, error)) {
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
        if (!finished) {
            result.elapsedMs = elapsed.elapsed();
        }
    }
    return result;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Score synthetic CACT translation examples."));
    parser.addHelpOption();
    const QCommandLineOption model(QStringLiteral("ollama-model"), QStringLiteral("Local model to evaluate."),
                                   QStringLiteral("name"));
    const QCommandLineOption port(QStringLiteral("ollama-port"), QStringLiteral("Local HTTP port."),
                                  QStringLiteral("port"), QString::number(OllamaTranslationBackend::DefaultPort));
    const QCommandLineOption dictionary(QStringLiteral("dictionary"), QStringLiteral("CACT SQLite dictionary."),
                                        QStringLiteral("file"));
    const QCommandLineOption fixture(QStringLiteral("cases"),
                                    QStringLiteral("Read a local synthetic case file. Implies --metrics-only."),
                                    QStringLiteral("file"));
    const QCommandLineOption metrics(QStringLiteral("metrics-only"),
                                     QStringLiteral("Output JSON Lines metrics without text or case IDs."));
    parser.addOptions({model, port, dictionary, fixture, metrics});
    parser.process(app);

    const bool externalFixture = parser.isSet(fixture);
    const bool metricsOnly = externalFixture || parser.isSet(metrics);
    const auto fixturePath = externalFixture ? parser.value(fixture) : QStringLiteral(":/cact/eval/translation_quality.json");
    auto cases = loadCases(fixturePath);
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
    if (metricsOnly) {
        for (auto &sample : cases) {
            const auto &request = sample.request;
            sample.hintCount = terms.hints(request.text, request.source, request.target).size();
        }
    }

    constexpr auto timeout = OllamaTranslationBackend::DefaultTimeout;
    OllamaTranslationBackend backend(modelName, localPort, timeout, std::move(terms));
    int completed = 0;
    int passed = 0;
    for (const auto &sample : cases) {
        const auto result = translate(backend, sample.request, timeout);
        auto missing = missedChecks(sample, result.translated);
        const bool checksPassed = result.succeeded && missing.isEmpty();
        auto quantity = QStringLiteral("not_checked");
        if (result.succeeded) {
            const auto check = cact::checkTranslationQuantities(sample.request.text, sample.request.source,
                                                               result.translated);
            quantity = quantityLabel(check);
            if (check != QuantityCheck::Preserved) {
                missing.append(QStringLiteral("quantity_guard"));
            }
        }
        const bool accepted = result.succeeded && missing.isEmpty();
        completed += result.succeeded;
        passed += accepted;
        QJsonObject row{{QStringLiteral("completed"), result.succeeded},
                        {QStringLiteral("elapsed_ms"), result.elapsedMs},
                        {QStringLiteral("quantity_guard"), quantity}};
        if (metricsOnly) {
            row.insert(QStringLiteral("lang"),
                       sample.request.source == TranslationLanguage::English ? QStringLiteral("en") : QStringLiteral("ko"));
            row.insert(QStringLiteral("checks_passed"), checksPassed);
            row.insert(QStringLiteral("passed"), accepted);
            row.insert(QStringLiteral("hints"), sample.hintCount);
            const auto semantic = semanticMetrics(sample, missing, result.succeeded);
            if (!semantic.isEmpty()) {
                row.insert(QStringLiteral("semantic"), semantic);
            }
        } else {
            row.insert(QStringLiteral("case"), sample.id);
            row.insert(QStringLiteral("translation"), result.translated);
            row.insert(QStringLiteral("missing"), QJsonArray::fromStringList(missing));
        }
        out << QJsonDocument(row).toJson(QJsonDocument::Compact) << '\n';
    }
    if (!metricsOnly) {
        out << "Required checks passed in " << passed << '/' << cases.size() << " cases.\n";
    }
    if (completed != cases.size()) {
        return 2;
    }
    return passed == completed ? 0 : 1;
}
