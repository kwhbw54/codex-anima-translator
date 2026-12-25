#include "term_dictionary.h"
#include "term_dictionary_fixture.h"

#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

namespace {

using cact::TermDictionary;
using enum cact::TranslationLanguage;

class TermDictionaryTest final : public QObject {
    Q_OBJECT

private slots:
    void opensOnlyTheExportAndPreservesItsBytes();
    void omitsMissingAndAmbiguousTranslations();
    void matchesBoundedTermsAndKoreanParticles();
    void outgoingJapaneseGlossary();
    void rejectsMissingOutdatedAndOversizedDictionaries();
#ifdef CACT_TERM_EXPORT_PYTHON
    void loadsAnExportFromCatalogNameColumns();
    void leavesExistingAndRejectedExportsUntouched();
#endif
};

void TermDictionaryTest::opensOnlyTheExportAndPreservesItsBytes()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QFile file(directory.filePath(QStringLiteral("terms #辞書%?.sqlite")));
    QVERIFY(cact::test::writeTermDictionary(file.fileName(), {{QStringLiteral("Healer"), QStringLiteral("치유사"),
                                                             QStringLiteral("ヒーラー")}}));
    QVERIFY(file.setPermissions(QFileDevice::ReadOwner));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto original = file.readAll();
    file.close();

    const auto dictionary = TermDictionary::load(file.fileName());
    QVERIFY(dictionary);
    QCOMPARE(dictionary->lookup(u" ＨＥＡＬＥＲ ", English, Japanese), QStringLiteral("ヒーラー"));
    QCOMPARE(dictionary->lookup(u"치유사", Korean, English), QStringLiteral("Healer"));
    QCOMPARE(dictionary->lookup(u"ヒーラー", Japanese, Korean), QStringLiteral("치유사"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), original);
    QCOMPARE(QDir(directory.path()).entryList(QDir::Files), QStringList{QFileInfo(file).fileName()});
}

void TermDictionaryTest::omitsMissingAndAmbiguousTranslations()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("dictionary.sqlite"));
    QVERIFY(cact::test::writeTermDictionary(path, {
        {QStringLiteral("gem"), {}, QStringLiteral("宝石")},
        {QStringLiteral("mine"), QStringLiteral("광산"), QStringLiteral("鉱山")},
        {QStringLiteral("MINE"), QStringLiteral("지뢰"), QStringLiteral("地雷")},
        {QStringLiteral("invalid"), {}, QStringLiteral("行\n区切り")},
        {QStringLiteral("oversized"), {}, QString(TermDictionary::MaxTermUnits + 1, u'名')},
    }));
    const auto dictionary = TermDictionary::load(path);
    QVERIFY(dictionary);
    QCOMPARE(dictionary->lookup(u"gem", English, Japanese), QStringLiteral("宝石"));
    QVERIFY(dictionary->lookup(u"gem", English, Korean).isEmpty());
    QVERIFY(dictionary->lookup(u"unknown", English, Japanese).isEmpty());
    QVERIFY(dictionary->lookup(u"mine", English, Japanese).isEmpty());
    QVERIFY(dictionary->lookup(u"invalid", English, Japanese).isEmpty());
    QVERIFY(dictionary->lookup(u"oversized", English, Japanese).isEmpty());
    QCOMPARE(dictionary->lookup(u"지뢰", Korean, Japanese), QStringLiteral("地雷"));
    QVERIFY(dictionary->hints(u"Watch for a mine.", English, Japanese).isEmpty());
}

void TermDictionaryTest::outgoingJapaneseGlossary()
{
    const TermDictionary bundled;
    const auto hints = bundled.hints(u"今から猛毒に行く？そのあと湖庭園ハード募集", Japanese, English);
    QCOMPARE(hints.size(), 2);
    QCOMPARE(hints.first().target, QStringLiteral("VG"));
    QCOMPARE(hints.last().target, QStringLiteral("LG Hard"));
    QCOMPARE(bundled.lookup(u"英雄の墓", Japanese, English), QStringLiteral("Heroes Tomb"));
    QVERIFY(bundled.hints(u"英雄的な行動と猛毒性", Japanese, English).isEmpty());
    QVERIFY(bundled.hints(u"英雄に行く", Japanese, French).isEmpty());
    const auto prompt = bundled.glossaryInstruction({QStringLiteral("背徳行こう"), Japanese, English,
                                                     cact::TranslationRequest::Kind::Outgoing});
    QVERIFY(prompt.contains(QStringLiteral("\"target\":\"IC\"")));
    const QTemporaryDir directory;
    const auto path = directory.filePath(QStringLiteral("terms.sqlite"));
    QVERIFY(cact::test::writeTermDictionary(path, {
        {QStringLiteral("Wind Gate"), QStringLiteral("바람문"), QStringLiteral("風見門")},
        {QStringLiteral("Venom Ground"), QStringLiteral("합성 던전"), QStringLiteral("猛毒の教練場")},
    }));
    const auto dictionary = TermDictionary::load(path);
    QVERIFY(dictionary);
    const auto korean = dictionary->hints(u"あとで風見門で集合して猛毒に行く", Japanese, Korean);
    QCOMPARE(korean.size(), 2);
    QCOMPARE(korean.first().target, QStringLiteral("바람문"));
    QCOMPARE(korean.last().target, QStringLiteral("합성 던전"));
}

void TermDictionaryTest::matchesBoundedTermsAndKoreanParticles()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("dictionary.sqlite"));
    QList<cact::test::TermRow> rows{
        {QStringLiteral("gate"), QStringLiteral("문"), QStringLiteral("門")},
        {QStringLiteral("north gate"), QStringLiteral("북문"), QStringLiteral("北門")},
        {QStringLiteral("healer"), QStringLiteral("치유사"), QStringLiteral("ヒーラー")},
        {QStringLiteral("Vicious Mansion"), QStringLiteral("합성 저택"), QStringLiteral("試験邸宅")},
    };
    QString many;
    for (int i = 0; i <= TermDictionary::MaxHints; ++i) {
        const auto term = QStringLiteral("Item%1").arg(i);
        rows.append({term, {}, QString::number(i)});
        many += term + u' ';
    }
    QVERIFY(cact::test::writeTermDictionary(path, rows));
    const auto dictionary = TermDictionary::load(path);
    QVERIFY(dictionary);
    const auto english = dictionary->hints(u"Healer at NORTH GATE, not gatekeeper. Healer waits.", English, Japanese);
    QCOMPARE(english.size(), 2);
    QCOMPARE(english.at(0).target, QStringLiteral("ヒーラー"));
    QCOMPARE(english.at(1).target, QStringLiteral("北門"));
    const auto korean = dictionary->hints(u"치유사가 북문에서 기다려요. 북문장치는 그대로.", Korean, Japanese);
    QCOMPARE(korean.size(), 2);
    QCOMPARE(korean.at(0).target, QStringLiteral("ヒーラー"));
    QCOMPARE(korean.at(1).target, QStringLiteral("北門"));
    const auto mixed = dictionary->hints(u"NORTH GATE에서 어비 갈 분과 VGhard 갈 분이 만나요.", Korean, Japanese);
    QCOMPARE(mixed.size(), 3);
    QCOMPARE(mixed.at(0).target, QStringLiteral("北門"));
    QCOMPARE(mixed.at(1).target, QStringLiteral("試験邸宅ハード"));
    QCOMPARE(mixed.at(2).target, QStringLiteral("猛毒ハード"));
    const auto dungeons = dictionary->hints(u"어맹에서도 만나고 어비에서는 기다려요.", Korean, Japanese);
    QCOMPARE(dungeons.size(), 2);
    QCOMPARE(dungeons.at(0).target, QStringLiteral("猛毒ハード"));
    QCOMPARE(dungeons.at(1).target, QStringLiteral("試験邸宅ハード"));
    const auto chat = dictionary->hints(u"사던에 갈 분은 거섬에서 만나요. 하이브도 환영.", Korean, Japanese);
    QCOMPARE(chat.size(), 3);
    QCOMPARE(chat.at(0).target, QStringLiteral("邪悪な英雄の墓"));
    QCOMPARE(chat.at(1).target, QStringLiteral("巨人の島"));
    QCOMPARE(chat.at(2).target, QStringLiteral("ハイブリッド"));
    const auto jobs = dictionary->hints(u"기도자와 그림자기사, 검투사", Korean, Japanese);
    QCOMPARE(jobs.size(), 3);
    QCOMPARE(jobs.at(0).target, QStringLiteral("プライヤー"));
    QCOMPARE(jobs.at(1).target, QStringLiteral("ドゥームナイト"));
    QCOMPARE(jobs.at(2).target, QStringLiteral("剣闘士"));
    QVERIFY(dictionary->hints(u"그림자 전술", Korean, Japanese).isEmpty());
    const auto areas = dictionary->hints(u"해오름에서 달오름과 칼바람 골짜기로 가요.", Korean, Japanese);
    QCOMPARE(areas.size(), 3);
    QCOMPARE(areas.at(0).target, QStringLiteral("日の出の山"));
    QCOMPARE(areas.at(1).target, QStringLiteral("月昇りの山"));
    QCOMPARE(areas.at(2).target, QStringLiteral("烈風の谷"));
    QCOMPARE(dictionary->lookup(u"해오름 마을", Korean, Japanese), QStringLiteral("日昇りの町"));
    QCOMPARE(dictionary->lookup(u"어맹", Korean, Japanese), QStringLiteral("猛毒ハード"));
    QCOMPARE(dictionary->hints(many, English, Japanese).size(), TermDictionary::MaxHints);
}

void TermDictionaryTest::rejectsMissingOutdatedAndOversizedDictionaries()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto missing = directory.filePath(QStringLiteral("missing.sqlite"));
    QVERIFY(!TermDictionary::load(missing));
    QVERIFY(!QFileInfo::exists(missing));
    const auto outdated = directory.filePath(QStringLiteral("outdated.sqlite"));
    QVERIFY(cact::test::writeTermDictionary(outdated, {}, 2));
    QVERIFY(!TermDictionary::load(outdated));
    const auto tooMany = directory.filePath(QStringLiteral("too-many.sqlite"));
    QVERIFY(cact::test::writeTermDictionary(tooMany, QList<cact::test::TermRow>(TermDictionary::MaxRows + 1)));
    QVERIFY(!TermDictionary::load(tooMany));

    const auto active = directory.filePath(QStringLiteral("active.sqlite"));
    QVERIFY(cact::test::writeTermDictionary(active, {}));
    QFile sidecar(active + QStringLiteral("-wal"));
    QVERIFY(sidecar.open(QIODevice::WriteOnly));
    QCOMPARE(sidecar.write("synthetic"), 9);
    sidecar.close();
    QVERIFY(!TermDictionary::load(active));
    QVERIFY(sidecar.open(QIODevice::ReadOnly));
    QCOMPARE(sidecar.readAll(), QByteArrayLiteral("synthetic"));
}

#ifdef CACT_TERM_EXPORT_PYTHON
bool writeCsv(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.flush();
}

int exportDictionary(const QStringList &arguments)
{
    QProcess exporter;
    exporter.start(QStringLiteral(CACT_TERM_EXPORT_PYTHON),
                   QStringList{QStringLiteral(CACT_TERM_EXPORT_SCRIPT)} + arguments);
    if (!exporter.waitForFinished(10000) || exporter.exitStatus() != QProcess::NormalExit) {
        qWarning() << exporter.errorString();
        return -1;
    }
    return exporter.exitCode();
}

void TermDictionaryTest::loadsAnExportFromCatalogNameColumns()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto items = directory.filePath(QStringLiteral("items.csv"));
    const auto locations = directory.filePath(QStringLiteral("locations.csv"));
    const auto output = directory.filePath(QStringLiteral("terms #辞書.sqlite"));
    QVERIFY(writeCsv(items, QByteArrayLiteral(
        "\xef\xbb\xbfItemClass,Name_en,Name_ko,Name_ja,Description_en\n"
        "USEUP,\"Travel, kit\",여행 도구,旅行用具,\"Unused, description\"\n"
        "USEUP,Water Flask,,水筒,\n"
        "GEAR,Training Shield,훈련 방패,練習盾,\n"
    )));
    QVERIFY(writeCsv(locations, QByteArrayLiteral(
        "Name_ja,Name_ko,Name_en\n"
        "風見門,바람문,Wind Gate\n"
        "風見門,바람문,Wind Gate\n"
        "訓練坑道,연습 갱도,Practice Mine\n"
        "練習地雷,연습 지뢰,Practice Mine\n"
    )));
    QCOMPARE(exportDictionary({QStringLiteral("--output"), output, QStringLiteral("--item-class"),
                               QStringLiteral("USEUP"), items, locations}), 0);
    const auto dictionary = TermDictionary::load(output);
    QVERIFY(dictionary);
    QCOMPARE(dictionary->lookup(u"TRAVEL, KIT", English, Japanese), QStringLiteral("旅行用具"));
    QCOMPARE(dictionary->lookup(u"水筒", Japanese, English), QStringLiteral("Water Flask"));
    QVERIFY(dictionary->lookup(u"水筒", Japanese, Korean).isEmpty());
    QCOMPARE(dictionary->lookup(u"바람문", Korean, Japanese), QStringLiteral("風見門"));
    QVERIFY(dictionary->lookup(u"Training Shield", English, Japanese).isEmpty());
    QVERIFY(dictionary->lookup(u"Practice Mine", English, Japanese).isEmpty());
    const auto hints = dictionary->hints(u"바람문에서 봐요.", Korean, Japanese);
    QCOMPARE(hints.size(), 1);
    QCOMPARE(hints.first().target, QStringLiteral("風見門"));
    QVERIFY(!QFileInfo::exists(output + QStringLiteral("-wal")));
    QVERIFY(!QFileInfo::exists(output + QStringLiteral("-journal")));
}

void TermDictionaryTest::leavesExistingAndRejectedExportsUntouched()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto terms = directory.filePath(QStringLiteral("terms.csv"));
    const auto output = directory.filePath(QStringLiteral("new.sqlite"));
    const QByteArray header = QByteArrayLiteral("Name_en,Name_ko,Name_ja\n");
    const QByteArray contents = header + QByteArrayLiteral("Synthetic Cup,연습 잔,練習用カップ\n");
    QVERIFY(writeCsv(terms, contents));
    const auto outputOption = QStringLiteral("--output");
    QCOMPARE(exportDictionary({outputOption, terms, terms}), 2);
    QFile unchanged(terms);
    QVERIFY(unchanged.open(QIODevice::ReadOnly));
    QCOMPARE(unchanged.readAll(), contents);
    unchanged.close();

    QVERIFY(writeCsv(terms, header + QByteArrayLiteral("Missing a column,고장\n")));
    QCOMPARE(exportDictionary({outputOption, output, terms}), 2);
    QVERIFY(!QFileInfo::exists(output));

    QByteArray tooMany = header;
    for (int index = 0; index <= TermDictionary::MaxRows; ++index) {
        tooMany += QByteArrayLiteral("Synthetic ") + QByteArray::number(index) + QByteArrayLiteral(",,練習用\n");
    }
    QVERIFY(writeCsv(terms, tooMany));
    QCOMPARE(exportDictionary({outputOption, output, terms}), 2);
    QVERIFY(!QFileInfo::exists(output));
}
#endif

} // namespace

QTEST_GUILESS_MAIN(TermDictionaryTest)
#include "term_dictionary_test.moc"
