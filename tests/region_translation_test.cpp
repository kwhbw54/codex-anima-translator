#include "region_translation.h"

#include <QtTest>

namespace {
using namespace cact;

class Recorder final : public TranslationBackend {
public:
    void submit(quint64 id, TranslationRequest request) override
    {
        calls.append(request);
        emit finished(id, QStringLiteral("門で待って。"), true);
    }
    QList<TranslationRequest> calls;
};

class RegionTranslationTest final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        const auto dir = QFile::encodeName(QCoreApplication::applicationDirPath());
        QVERIFY(QFileInfo(QCoreApplication::applicationDirPath() + "/xdotool").isExecutable());
        qputenv("PATH", dir + ":" + qgetenv("PATH"));
        qputenv("CACT_OCR_TESSERACT", dir + "/synthetic-tesseract");
        qputenv("CACT_OCR_TESSDATA", "synthetic data");
        qunsetenv("CACT_OCR_LIBRARY_PATH");
    }

    void reviewsPrivateSelectionBeforeAnyRequest()
    {
        Recorder backend;
        RegionTranslation task(backend, nullptr, RegionTranslation::Mode::ReviewFirst);
        task.setReviewDestination(backend, QStringLiteral("ChatGPT"), true);
        QSignalSpy previews(&task, &RegionTranslation::previewReady);
        qputenv("CACT_TEST_TEXT", "Synthetic: Wait at the gate.");
        task.start(42, QRect(11, 17, 100, 40));
        QTRY_COMPARE_WITH_TIMEOUT(previews.size(), 1, 10000);
        QCOMPARE(previews.first().first().toString(), QStringLiteral("Synthetic: Wait at the gate."));
        QVERIFY(task.original().isEmpty());
        QVERIFY(!task.busy());
        QVERIFY(backend.calls.isEmpty());
        const auto body = QStringLiteral("Wait at the gate.");
        task.translateReviewed(body, {});
        task.translateReviewed(body, QStringLiteral("Gemini"));
        QVERIFY(backend.calls.isEmpty());
        task.translateReviewed(body, QStringLiteral("ChatGPT"));
        QCOMPARE(backend.calls.size(), 1);
        QCOMPARE(backend.calls.first().text, body);
        QCOMPARE(task.translation(), QStringLiteral("門で待って。"));
        task.clear();
        QVERIFY(task.original().isEmpty());
        QVERIFY(task.translation().isEmpty());
    }

    void readsSelection()
    {
        Recorder backend;
        RegionTranslation task(backend);
        QVERIFY(task.available());
        qputenv("CACT_TEST_TEXT", "  Wait  \n\n at the gate.  ");
        task.start(42, QRect(11, 17, 1400, 540));
        QTRY_VERIFY_WITH_TIMEOUT(task.status() != QStringLiteral("読み取り中…"), 10000);
        QCOMPARE(task.status(), QString{});
        QCOMPARE(backend.calls.size(), 1);
        const auto request = backend.calls.first();
        QCOMPARE(request.text, QStringLiteral("Wait\nat the gate."));
        QCOMPARE(request.kind, TranslationRequest::Kind::Region);
        QCOMPARE(request.source, TranslationLanguage::English);
        QCOMPARE(request.target, TranslationLanguage::Japanese);
        QCOMPARE(task.original(), request.text);
        QCOMPARE(task.translation(), QStringLiteral("門で待って。"));

        qputenv("CACT_TEST_TEXT", QString(700, QChar(u'門')).toUtf8());
        task.start(42, QRect(11, 17, 100, 40));
        QTRY_COMPARE(task.status(), QStringLiteral("文字が多すぎます。範囲を狭めてください。"));
        QVERIFY(task.original().isEmpty());
        QVERIFY(task.translation().isEmpty());
        QCOMPARE(backend.calls.size(), 1);

        qputenv("CACT_TEST_TEXT", "  \n ");
        task.start(42, QRect(11, 17, 100, 40));
        QTRY_COMPARE(task.status(), QStringLiteral("範囲内に読み取れる文字がありませんでした。"));
        QVERIFY(task.original().isEmpty());
        QCOMPARE(backend.calls.size(), 1);
    }
};
} // namespace

QTEST_GUILESS_MAIN(RegionTranslationTest)
#include "region_translation_test.moc"
