#include "term_dictionary.h"
#include "term_dictionary_fixture.h"

#include <QFile>
#include <QFileInfo>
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
    void rejectsMissingOutdatedAndOversizedDictionaries();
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

void TermDictionaryTest::matchesBoundedTermsAndKoreanParticles()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("dictionary.sqlite"));
    QList<cact::test::TermRow> rows{
        {QStringLiteral("gate"), QStringLiteral("문"), QStringLiteral("門")},
        {QStringLiteral("north gate"), QStringLiteral("북문"), QStringLiteral("北門")},
        {QStringLiteral("healer"), QStringLiteral("치유사"), QStringLiteral("ヒーラー")},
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

} // namespace

QTEST_GUILESS_MAIN(TermDictionaryTest)
#include "term_dictionary_test.moc"
