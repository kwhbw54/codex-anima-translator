#include "translation_quantity.h"

#include <QtTest>

using cact::QuantityCheck;
using cact::TranslationLanguage;

Q_DECLARE_METATYPE(QuantityCheck)
Q_DECLARE_METATYPE(TranslationLanguage)

namespace {

class TranslationQuantityTest final : public QObject {
    Q_OBJECT

private slots:
    void checksQuantities_data();
    void checksQuantities();
};

void TranslationQuantityTest::checksQuantities_data()
{
    using enum QuantityCheck;
    using enum TranslationLanguage;

    QTest::addColumn<TranslationLanguage>("language");
    QTest::addColumn<QString>("original");
    QTest::addColumn<QString>("translated");
    QTest::addColumn<QuantityCheck>("expected");

    QTest::newRow("no quantity") << Korean << QStringLiteral("광장에서 봐요.")
                                  << QStringLiteral("広場で会いましょう。") << Preserved;
    QTest::newRow("same language") << Japanese << QStringLiteral("二個半あります。")
                                    << QStringLiteral("二個半あります。") << Preserved;
    QTest::newRow("native Korean count") << Korean << QStringLiteral("회복약 두 개를 주세요.")
                                          << QStringLiteral("回復薬をふたつください。") << Preserved;
    QTest::newRow("compound Korean count") << Korean << QStringLiteral("회복약 스물한 개를 주세요.")
                                            << QStringLiteral("回復薬を二十一個ください。") << Preserved;
    QTest::newRow("spaced Korean number") << Korean << QStringLiteral("회복약 열 두 개를 주세요.")
                                           << QStringLiteral("回復薬を１２個ください。") << Preserved;
    QTest::newRow("sino Korean count") << Korean << QStringLiteral("회복약 십삼 개가 필요해요.")
                                        << QStringLiteral("回復薬が十三本必要です。") << Preserved;
    QTest::newRow("Arabic digits before Korean counter") << Korean << QStringLiteral("회복약3개가 있어요.")
                                                           << QStringLiteral("回復薬が３個あります。") << Preserved;
    QTest::newRow("Korean count confused with types") << Korean << QStringLiteral("치유사는 회복약 세 개가 필요해요.")
                                                       << QStringLiteral("ヒーラーは回復薬の3種が必要です。") << Mismatch;
    QTest::newRow("Korean count left in output") << Korean << QStringLiteral("회복약 두 개를 은방울 광장으로 가져와 주세요.")
                                                  << QStringLiteral("回復薬 두 개を銀鈴広場に持ってきてください。")
                                                  << Unverifiable;
    QTest::newRow("Korean count left alongside Japanese count") << Korean << QStringLiteral("회복약 두 개를 주세요.")
        << QStringLiteral("回復薬を2個、두 개をください。") << Unverifiable;
    QTest::newRow("Korean count adjoining Japanese text") << Korean << QStringLiteral("회복약 두 개를 주세요.")
        << QStringLiteral("回復薬を2個、回復薬두개를ください。") << Unverifiable;
    QTest::newRow("Korean counter before Japanese punctuation") << Korean << QStringLiteral("회복약 두 개를 주세요.")
        << QStringLiteral("回復薬を2個ください。2개。") << Unverifiable;
    QTest::newRow("Korean types preserved") << Korean << QStringLiteral("회복약 세 종류를 주세요.")
                                             << QStringLiteral("回復薬を3種類ください。") << Preserved;
    QTest::newRow("Korean count omitted") << Korean << QStringLiteral("회복약 두 개를 주세요.")
                                           << QStringLiteral("回復薬をください。") << Unverifiable;
    QTest::newRow("decimal is not an integer count") << Korean << QStringLiteral("회복약 두 개를 주세요.")
                                                      << QStringLiteral("回復薬を1.2個ください。") << Unverifiable;
    QTest::newRow("Korean range is uncertain") << Korean << QStringLiteral("회복약 두세 개를 주세요.")
                                                << QStringLiteral("回復薬を3個ください。") << Unverifiable;
    QTest::newRow("numeric range on input") << Korean << QStringLiteral("회복약 2~3개가 있어요.")
                                             << QStringLiteral("回復薬が3個あります。") << Unverifiable;
    QTest::newRow("native range on input") << Korean << QStringLiteral("회복약 두~세 개가 있어요.")
                                            << QStringLiteral("回復薬が3個あります。") << Unverifiable;
    QTest::newRow("English count") << English << QStringLiteral("Bring two healing potions.")
                                     << QStringLiteral("回復薬を二本持ってきてください。") << Preserved;
    QTest::newRow("English hyphenated count") << English << QStringLiteral("Bring twenty-three healing potions.")
                                                << QStringLiteral("回復薬を23個持ってきてください。") << Preserved;
    QTest::newRow("Japanese compound amount differs") << English << QStringLiteral("Bring three healing potions.")
                                                        << QStringLiteral("回復薬を十三個持ってきてください。") << Mismatch;
    QTest::newRow("Japanese half") << English << QStringLiteral("Bring two healing potions.")
                                     << QStringLiteral("回復薬を二個半持ってきてください。") << Unverifiable;
    QTest::newRow("Japanese ordinal") << English << QStringLiteral("Bring three healing potions.")
                                        << QStringLiteral("三個目の回復薬を持ってきてください。") << Unverifiable;
    QTest::newRow("English hundred is not an isolated one") << English << QStringLiteral("Bring one hundred potions.")
                                                               << QStringLiteral("回復薬を1個持ってきてください。")
                                                               << Unverifiable;
    QTest::newRow("ordered multiple counts") << English << QStringLiteral("Bring two potions and three vials.")
                                               << QStringLiteral("回復薬2個と小瓶3本を持ってきてください。") << Preserved;
    QTest::newRow("swapped counts") << English << QStringLiteral("Bring two potions and three vials.")
                                      << QStringLiteral("回復薬3個と小瓶2本を持ってきてください。") << Mismatch;
    QTest::newRow("made-up count") << English << QStringLiteral("Bring the healing potions.")
                                     << QStringLiteral("回復薬を2個持ってきてください。") << Mismatch;
    QTest::newRow("made-up Korean count") << Korean << QStringLiteral("북문에서 기다려 주세요.")
                                            << QStringLiteral("2 개") << Unverifiable;
    QTest::newRow("overlong decimal token") << English << QStringLiteral("Bring two healing potions.")
                                             << (QString(16000, u'9') + u'個') << Unverifiable;
    QTest::newRow("wrong unit family") << English << QStringLiteral("Bring three healing potions.")
                                         << QStringLiteral("回復薬を3箱持ってきてください。") << Mismatch;
}

void TranslationQuantityTest::checksQuantities()
{
    QFETCH(TranslationLanguage, language);
    QFETCH(QString, original);
    QFETCH(QString, translated);
    QFETCH(QuantityCheck, expected);
    QCOMPARE(cact::checkTranslationQuantities(original, language, translated), expected);
}

} // namespace

QTEST_GUILESS_MAIN(TranslationQuantityTest)
#include "translation_quantity_test.moc"
