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
    const auto perBundle = QStringLiteral("수정 12개당 토큰 1개로 교환돼요.");
    QTest::newRow("per bundle and result") << Korean << perBundle
        << QStringLiteral("水晶12個につきトークン1個に交換できます。") << Preserved;
    QTest::newRow("per bundle changed") << Korean << perBundle
        << QStringLiteral("水晶11個につきトークン1個に交換できます。") << Mismatch;
    QTest::newRow("per bundle missing") << Korean << perBundle
        << QStringLiteral("トークン1個に交換できます。") << Mismatch;
    QTest::newRow("per bundle reversed") << Korean << perBundle
        << QStringLiteral("水晶1個につきトークン12個に交換できます。") << Mismatch;
    QTest::newRow("per bundle native and attached numbers") << Korean
        << QStringLiteral("한 개당 두 개씩") << QStringLiteral("1つあたり2個ずつ") << Preserved;
    QTest::newRow("per person") << Korean
        << QStringLiteral("1명당 3개") << QStringLiteral("1人につき3個") << Preserved;
    QTest::newRow("compact per bundle") << Korean
        << QStringLiteral("12개당1개") << QStringLiteral("12個あたり1個") << Preserved;
    QTest::newRow("per bundle cannot be simplified") << Korean
        << QStringLiteral("12개당 2개") << QStringLiteral("6個あたり1個") << Mismatch;
    QTest::newRow("Korean solo expression with a Japanese person counter") << Korean
        << QStringLiteral("혼자서도 갈 수 있어요.") << QStringLiteral("一人でも行けます。") << Preserved;
    QTest::newRow("Korean solo expression with an actual item count") << Korean
        << QStringLiteral("혼자 회복약 두 개를 가져갈게요.") << QStringLiteral("一人で回復薬を2個持っていきます。") << Preserved;
    QTest::newRow("Korean solo is not two people") << Korean
        << QStringLiteral("혼자서도 갈 수 있어요.") << QStringLiteral("二人でも行けます。") << Mismatch;
    QTest::newRow("Korean solo does not permit a changed item count") << Korean
        << QStringLiteral("혼자 회복약 두 개를 가져갈게요.") << QStringLiteral("一人で回復薬を3個持っていきます。") << Mismatch;
    QTest::newRow("Korean party count cannot be replaced by a solo idiom") << Korean
        << QStringLiteral("두 명이 갈게요.") << QStringLiteral("一人で行きます。") << Mismatch;
    QTest::newRow("a solo clause does not exempt a missing party count") << Korean
        << QStringLiteral("나는 혼자 가고 나중에 두 명이 와요.") << QStringLiteral("一人で行きます。") << Mismatch;
    const auto pair = QStringLiteral("Come to the north gate. 둘이 기다리고 있어요.");
    QTest::newRow("Korean standalone group size in bilingual chat") << Korean << pair
        << QStringLiteral("北門に来てください。2人で待っています。") << Preserved;
    QTest::newRow("Korean standalone group size cannot change") << Korean << pair
        << QStringLiteral("北門に来てください。3人で待っています。") << Mismatch;
    QTest::newRow("Korean standalone group size cannot disappear") << Korean << pair
        << QStringLiteral("北門に来てください。待っています。") << Unverifiable;
    QTest::newRow("Korean group adverb preserved") << Korean
        << QStringLiteral("셋이서 갈게요.") << QStringLiteral("3人で行きます。") << Preserved;
    QTest::newRow("Korean standalone count left in Japanese output") << Korean << pair
        << QStringLiteral("北門に来てください。둘이、2人で待っています。") << Unverifiable;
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
    QTest::newRow("Korean party slots preserved") << Korean << QStringLiteral("파티에 두 자리가 남았어요.")
        << QStringLiteral("パーティーに空きが2枠あります。") << Preserved;
    QTest::newRow("Korean party slots confused with items") << Korean << QStringLiteral("파티에 두 자리가 남았어요.")
        << QStringLiteral("パーティーに空きが2個あります。") << Mismatch;
    QTest::newRow("Korean available places matched as slots") << Korean << QStringLiteral("자리 세 칸 남았어요.")
        << QStringLiteral("空きが3枠あります。") << Preserved;
    QTest::newRow("Korean available places count changed") << Korean << QStringLiteral("자리 세 칸 남았어요.")
        << QStringLiteral("空きが2枠あります。") << Mismatch;
    QTest::newRow("Korean dungeon runs with compact spacing") << Korean
        << QStringLiteral("북쪽 동굴 두판더 돌고 끝낼게요.")
        << QStringLiteral("北側の洞窟を2回回って終わりにします。") << Preserved;
    QTest::newRow("Korean game counts using Japanese game counters") << Korean
        << QStringLiteral("동굴 두판더, 경기 세판더요.")
        << QStringLiteral("洞窟をあと2周、対戦はあと3試合です。") << Preserved;
    QTest::newRow("Korean compact game counts cannot be swapped") << Korean
        << QStringLiteral("동굴 두판더, 경기 세판더.")
        << QStringLiteral("洞窟をあと3周、対戦はあと2戦です。") << Mismatch;
    QTest::newRow("Korean clear count and party occupancy") << Korean
        << QStringLiteral("어맹 1클 가실분 귓 부탁드립니다. 4/6")
        << QStringLiteral("猛毒ハードを1回クリアしに行く方は、ささやきをお願いします（4/6）。") << Preserved;
    QTest::newRow("Korean party size before a follow-up condition") << Korean
        << QStringLiteral("동굴팟 3/6, 초보 환영합니다.")
        << QStringLiteral("洞窟PT（3/6人）、初心者歓迎です。") << Preserved;
    QTest::newRow("Korean party size before a follow-up condition cannot change") << Korean
        << QStringLiteral("동굴 파티 3/6, 초보 환영합니다.")
        << QStringLiteral("洞窟PT（4/6人）、初心者歓迎です。") << Mismatch;
    const auto postRecruitment = QStringLiteral("동굴에서 힐러 모서여 ~~ 2/6 초보도 괜춘");
    QTest::newRow("Korean recruitment size surrounded by text") << Korean << postRecruitment
        << QStringLiteral("洞窟の回復役募集（2/6人）。初心者も歓迎。") << Preserved;
    QTest::newRow("Korean recruitment size surrounded by text cannot change") << Korean << postRecruitment
        << QStringLiteral("洞窟の回復役募集（3/6人）。初心者も歓迎。") << Mismatch;
    QTest::newRow("Korean fraction followed by an item counter is not a party size") << Korean
        << QStringLiteral("물약 구해요 1/6병 남았어요.")
        << QStringLiteral("ポーションを探しています。1/6人です。") << Mismatch;
    QTest::newRow("Korean clear count cannot change") << Korean
        << QStringLiteral("동굴 2클 가실분 있나요? 3/6")
        << QStringLiteral("洞窟を3回クリアしに行く方はいますか？（3/6）") << Mismatch;
    QTest::newRow("Korean lap count and full clear count") << Korean
        << QStringLiteral("동굴 두 바퀴 돌고 숲 1클리어 할게요.")
        << QStringLiteral("洞窟を2周したあと、森を1クリアします。") << Preserved;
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
    QTest::newRow("relative pronoun is not an item") << English
        << QStringLiteral("I'm the one who lit the beacon.")
        << QStringLiteral("のろしを上げたのは私です。") << Preserved;
    QTest::newRow("relative pronoun with a real count") << English
        << QStringLiteral("The  ONE who's carrying two flags is here.")
        << QStringLiteral("旗を2本持っている人が来たよ。") << Preserved;
    QTest::newRow("changed count after a pronoun") << English
        << QStringLiteral("Find the one who brought two flags.")
        << QStringLiteral("旗を3本持ってきた人を探して。") << Mismatch;
    QTest::newRow("missing count after a pronoun") << English
        << QStringLiteral("Find the one who brought two flags.")
        << QStringLiteral("旗を持ってきた人を探して。") << Unverifiable;
    QTest::newRow("pronoun cannot justify an invented count") << English
        << QStringLiteral("Find the one who brought flags.")
        << QStringLiteral("旗を1本持ってきた人を探して。") << Mismatch;
    QTest::newRow("the one followed by a counter still counts") << English
        << QStringLiteral("Wait for the one healer who stayed behind.")
        << QStringLiteral("残った回復役2人を待って。") << Mismatch;
    const auto twoRuns = QStringLiteral("We'll do two runs. Meet by the bridge first.");
    QTest::newRow("English run count") << English << twoRuns
        << QStringLiteral("2周します。先に橋のそばで集合しましょう。") << Preserved;
    QTest::newRow("English run count cannot change") << English << twoRuns
        << QStringLiteral("3周します。先に橋のそばで集合しましょう。") << Mismatch;
    QTest::newRow("English run count cannot become an item count") << English << twoRuns
        << QStringLiteral("2個取ります。先に橋のそばで集合しましょう。") << Mismatch;
    const auto bossRuns = QStringLiteral("We can do 5 VG boss runs after lunch.");
    QTest::newRow("dungeon before run counter") << English << bossRuns
        << QStringLiteral("昼食後に猛毒のボスを5周できるよ。") << Preserved;
    QTest::newRow("dungeon run count may use times") << English << bossRuns
        << QStringLiteral("昼食後に猛毒のボスを5回倒せるよ。") << Preserved;
    QTest::newRow("dungeon runs are not items") << English << bossRuns
        << QStringLiteral("猛毒のボスから5個取れるよ。") << Mismatch;
    QTest::newRow("dungeon runs are not people") << English << bossRuns
        << QStringLiteral("猛毒のボスに5人で行ける。") << Mismatch;
    QTest::newRow("dungeon run count cannot change") << English << bossRuns
        << QStringLiteral("昼食後に猛毒のボスを2周できるよ。") << Mismatch;
    QTest::newRow("dungeon run count cannot disappear") << English << bossRuns
        << QStringLiteral("昼食後に猛毒のボスに行けるよ。") << Unverifiable;
    QTest::newRow("mixed dungeon runs and items") << English
        << QStringLiteral("Two Venom Ground full runs, one boss run, bring 3 potions.")
        << QStringLiteral("猛毒を通しで2周、ボスを1周、ポーションを3個持参。") << Preserved;
    QTest::newRow("a dungeon name alone is not a run counter") << English
        << QStringLiteral("Trade 4 VG boxes.") << QStringLiteral("猛毒を4周する。") << Mismatch;
    const auto compactTanks = QStringLiteral("3tanks ㅋㅋㅋ");
    QTest::newRow("compact English count in Korean chat") << Korean << compactTanks
        << QStringLiteral("タンク3人（笑）") << Preserved;
    QTest::newRow("compact English count in Korean chat cannot change") << Korean << compactTanks
        << QStringLiteral("タンク2人（笑）") << Mismatch;
    QTest::newRow("quantity isn't extracted from a player name") << English
        << QStringLiteral("Meet Synthetic3tanks by the gate.")
        << QStringLiteral("門の前でSynthetic3tanksさんと会ってください。") << Preserved;
    QTest::newRow("Chat timestamp with an item count") << English
        << QStringLiteral("12-14 10:45\nBring two flags.")
        << QStringLiteral("12-14 10:45\n旗を2本持ってきてください。") << Preserved;
    QTest::newRow("Changed timestamp") << English << QStringLiteral("Meet at 10:45.")
        << QStringLiteral("10:40に会いましょう。") << Mismatch;
    const auto englishReservation = QStringLiteral("Moon Vault [47+] 2/6 (one of the slots is reserved so 3/6)");
    QTest::newRow("English party size with reserved slots and a level threshold") << English << englishReservation
        << QStringLiteral("月の宝物庫はLv47以上、2/6（予約1枠を含めると3/6）です。") << Preserved;
    QTest::newRow("English party minimum level changed") << English << englishReservation
        << QStringLiteral("月の宝物庫はLv49以上、2/6人（予約1枠込みで3/6人）です。") << Mismatch;
    QTest::newRow("English party level threshold reversed") << English << englishReservation
        << QStringLiteral("月の宝物庫はLv47以下、2/6人（予約1枠込みで3/6人）です。") << Mismatch;
    QTest::newRow("English reserved slots changed") << English << englishReservation
        << QStringLiteral("月の宝物庫はLv47以上、2/6人（予約2枠込みで3/6人）です。") << Mismatch;
    QTest::newRow("English availability after reservations omitted") << English << englishReservation
        << QStringLiteral("月の宝物庫はLv47以上、2/6人で予約1枠です。") << Mismatch;
    QTest::newRow("English tank count") << English << QStringLiteral("We still need two tanks.")
        << QStringLiteral("タンクがあと2人必要です。") << Preserved;
    QTest::newRow("English party size followed by a contact request") << English
        << QStringLiteral("Recruiting for Moon Vault, 3/6 add me on Discord.")
        << QStringLiteral("月の宝物庫の参加者募集（3/6人）。Discordで連絡して。") << Preserved;
    const auto minimumBefore = QStringLiteral("37+ IC, dps/heal (4/6).");
    QTest::newRow("bare English minimum level before a dungeon name") << English << minimumBefore
        << QStringLiteral("背徳、Lv37以上の火力役／回復役募集（4/6人）。") << Preserved;
    QTest::newRow("bare English minimum level cannot change") << English << minimumBefore
        << QStringLiteral("背徳、Lv38以上の火力役／回復役募集（4/6人）。") << Mismatch;
    QTest::newRow("English minimum appended to the dungeon code") << English
        << QStringLiteral("IC+37: healer (4/6).")
        << QStringLiteral("背徳、Lv37以上の回復役募集（4/6人）。") << Preserved;
    QTest::newRow("English minimum between the dungeon and roles") << English
        << QStringLiteral("BI 51+ DPS (4/6).")
        << QStringLiteral("魔獣地獄、Lv51以上の火力役募集（4/6人）。") << Preserved;
    QTest::newRow("minimum level before the hard dungeon alias") << English
        << QStringLiteral("+54 HARD IC DPS (4/6).")
        << QStringLiteral("背徳ハード、Lv54以上の火力役募集（4/6人）。") << Preserved;
    const auto wrappedMinimum = QStringLiteral("VG Hard (51+) Boss Run // tank (4/6).");
    QTest::newRow("minimum level in parentheses after a hard dungeon") << English << wrappedMinimum
        << QStringLiteral("猛毒ハードのボス攻略、Lv51以上のタンク役募集（4/6人）。") << Preserved;
    QTest::newRow("minimum level in parentheses cannot change") << English << wrappedMinimum
        << QStringLiteral("猛毒ハードのボス攻略、Lv52以上のタンク役募集（4/6人）。") << Mismatch;
    const auto rolesAfterSize = QStringLiteral("IC 36+ 3/6 NEED DPS AND HEALER");
    QTest::newRow("English roster before a role request") << English << rolesAfterSize
        << QStringLiteral("背徳、Lv36以上の火力役／回復役募集（3/6人）。") << Preserved;
    QTest::newRow("English roster before a role request cannot change") << English << rolesAfterSize
        << QStringLiteral("背徳、Lv36以上の火力役／回復役募集（4/6人）。") << Mismatch;
    const auto englishDungeonList = QStringLiteral("[ 35 , 50 DUNS ] need healer 4/6");
    QTest::newRow("English bracketed dungeon levels") << English << englishDungeonList
        << QStringLiteral("背徳（Lv35）・魔獣地獄（Lv50）、回復役募集（4/6人）。") << Preserved;
    QTest::newRow("English bracketed dungeon levels cannot be reversed") << English << englishDungeonList
        << QStringLiteral("魔獣地獄（Lv50）・背徳（Lv35）、回復役募集（4/6人）。") << Mismatch;
    const auto ownRoleParty = QStringLiteral("daily quest need DPS 2/3 im tank");
    QTest::newRow("party size before the speaker's role") << English << ownRoleParty
        << QStringLiteral("デイリーで火力役募集（2/3人）。自分はタンク役です。") << Preserved;
    QTest::newRow("party size before the speaker's role cannot change") << English << ownRoleParty
        << QStringLiteral("デイリーで火力役募集（2/4人）。自分はタンク役です。") << Mismatch;
    QTest::newRow("mixed English word count") << Korean << QStringLiteral("북문에서 만나요. Bring two flags.")
        << QStringLiteral("北門で会いましょう。旗を2本持ってきてください。") << Preserved;
    QTest::newRow("mixed English digit and Korean count") << Korean
        << QStringLiteral("Bring 3 flags, 회복약 2 개도 가져오세요.")
        << QStringLiteral("旗を3本、回復薬も2個持ってきてください。") << Preserved;
    QTest::newRow("mixed count order changed") << Korean
        << QStringLiteral("Bring 3 flags, 회복약 2 개도 가져오세요.")
        << QStringLiteral("旗を2本、回復薬も3個持ってきてください。") << Mismatch;
    QTest::newRow("mixed English count omitted") << Korean
        << QStringLiteral("회복약 두 개를 가져오세요. Bring three flags too.")
        << QStringLiteral("回復薬を2個と旗を持ってきてください。") << Mismatch;
    QTest::newRow("mixed English recruitment roles") << Korean << QStringLiteral("광장에서 모여요. Need 2 DPS.")
        << QStringLiteral("広場に集合しましょう。火力役を2人募集します。") << Preserved;
    QTest::newRow("mixed party status without a count") << Korean << QStringLiteral("TOH 42+ (3/6) 같이 가요.")
        << QStringLiteral("TOHのレベル42以上（3/6）、一緒に行きましょう。") << Preserved;
    const auto beforeMixedRoles = QStringLiteral("VG 33+ 맹독 가실 분 3/6 힐러 dps. 북문에서 출발해요.");
    QTest::newRow("mixed roster followed by a bare Korean role") << Korean << beforeMixedRoles
        << QStringLiteral("猛毒、Lv33以上の回復役／火力役募集（3/6人）。北門から出発します。") << Preserved;
    QTest::newRow("mixed roster followed by a bare Korean role cannot change") << Korean << beforeMixedRoles
        << QStringLiteral("猛毒、Lv33以上の回復役／火力役募集（4/6人）。北門から出発します。") << Mismatch;
    QTest::newRow("mixed roster followed by a bare Korean role cannot disappear") << Korean << beforeMixedRoles
        << QStringLiteral("猛毒、Lv33以上の回復役／火力役募集。北門から出発します。") << Mismatch;
    QTest::newRow("mixed roster followed by a bare English role") << Korean
        << QStringLiteral("맹독 가실 분 3/6 healer 딜러")
        << QStringLiteral("猛毒、回復役／火力役募集（3/6人）。") << Preserved;
    const auto dungeonTour = QStringLiteral("합성 동굴과 지하묘지 같이 가요. 36, 43 DUNS 2 DPS 3/6~~");
    const auto dungeonTourWithLevels = QStringLiteral("合成洞窟Lv36・地下墓地レベル43、火力役を2人募集（3/6人）。");
    QTest::newRow("multilingual dungeon levels and role count") << Korean << dungeonTour
        << dungeonTourWithLevels << Preserved;
    const auto decoratedTour = QStringLiteral("합성 동굴과 지하묘지 같이 가요. 36, 43 DUNS 2 DPS 3/6__✨");
    QTest::newRow("decorated roster keeps its status") << Korean << decoratedTour
        << dungeonTourWithLevels << Preserved;
    QTest::newRow("decorated roster with changed capacity") << Korean << decoratedTour
        << QStringLiteral("合成洞窟Lv36・地下墓地Lv43、火力役を2人募集（3/8人）。") << Mismatch;
    QTest::newRow("multilingual dungeon levels reversed") << Korean << dungeonTour
        << QStringLiteral("合成洞窟Lv43・地下墓地Lv36、火力役を2人募集（3/6人）。") << Mismatch;
    QTest::newRow("multilingual dungeon level missing") << Korean << dungeonTour
        << QStringLiteral("合成洞窟Lv36・地下墓地、火力役を2人募集（3/6人）。") << Mismatch;
    QTest::newRow("multilingual dungeon role count changed") << Korean << dungeonTour
        << QStringLiteral("合成洞窟Lv36・地下墓地Lv43、火力役を1人募集（3/6人）。") << Mismatch;
    const auto singleDungeon = QStringLiteral("동굴 갈 분 모셔요 38 DUN healer 3/6");
    QTest::newRow("single dungeon level preserved") << Korean << singleDungeon
        << QStringLiteral("合成洞窟（Lv38）、回復役募集（3/6人）。") << Preserved;
    QTest::newRow("single dungeon level cannot change") << Korean << singleDungeon
        << QStringLiteral("合成洞窟（Lv39）、回復役募集（3/6人）。") << Mismatch;
    QTest::newRow("English word dungeons can still be counted") << Korean
        << QStringLiteral("나중에 봐요. Clear 38 dungeons by Friday.")
        << QStringLiteral("またあとで。金曜までにダンジョンを38個クリアして。") << Preserved;
    QTest::newRow("Korean party status with a Japanese counter") << Korean
        << QStringLiteral("탱커 한 명 모집해요 (3/6).")
        << QStringLiteral("タンクを1人募集しています（3/6人）。") << Preserved;
    const auto compactHeadcount = QStringLiteral("동굴에 갈 힐러두분 모셔여 (3/6).");
    QTest::newRow("Korean compact recruitment headcount") << Korean << compactHeadcount
        << QStringLiteral("洞窟に行く回復役を2人募集（3/6人）。") << Preserved;
    QTest::newRow("Korean compact recruitment headcount cannot change") << Korean << compactHeadcount
        << QStringLiteral("洞窟に行く回復役を1人募集（3/6人）。") << Mismatch;
    QTest::newRow("Korean compact recruitment headcount cannot disappear") << Korean << compactHeadcount
        << QStringLiteral("洞窟に行く回復役を募集（3/6人）。") << Unverifiable;
    const auto additionalPlayers = QStringLiteral("동굴 가실 힐러포함외 두분 모셔요 (3/6).");
    QTest::newRow("Korean headcount additional to a specified role") << Korean << additionalPlayers
        << QStringLiteral("洞窟、回復役とほか2人募集（3/6人）。") << Preserved;
    QTest::newRow("Korean additional headcount cannot change") << Korean << additionalPlayers
        << QStringLiteral("洞窟、回復役とほか1人募集（3/6人）。") << Mismatch;
    const auto openInvitation = QStringLiteral("영던가실분 2분 오세여 (4/6)");
    QTest::newRow("Korean compact invitation counts players") << Korean << openInvitation
        << QStringLiteral("英雄に行く方をあと2人募集（4/6人）。") << Preserved;
    QTest::newRow("Korean compact invitation cannot change headcount") << Korean << openInvitation
        << QStringLiteral("英雄に行く方をあと1人募集（4/6人）。") << Mismatch;
    const auto alternateRole = QStringLiteral("맹독 힐러 없이 갈 두 분 또는 힐러 님 (3/6)");
    QTest::newRow("Korean headcount before an alternative role") << Korean << alternateRole
        << QStringLiteral("猛毒、回復役なしで行ける方をあと2人、または回復役募集（3/6人）。") << Preserved;
    QTest::newRow("Korean headcount before an alternative role cannot change") << Korean << alternateRole
        << QStringLiteral("猛毒、回復役なしで行ける方をあと1人、または回復役募集（3/6人）。") << Mismatch;
    QTest::newRow("Korean headcount before an alternative role cannot disappear") << Korean << alternateRole
        << QStringLiteral("猛毒、回復役なしで行ける方、または回復役募集（3/6人）。") << Unverifiable;
    QTest::newRow("Korean open recruitment counts players without an invitation verb") << Korean
        << QStringLiteral("사던 검투 무희 제외 아무나 두분")
        << QStringLiteral("邪悪な英雄の墓、剣闘士・ダンサー以外であと2人募集。") << Preserved;
    QTest::newRow("Korean role and a headcount without an invitation verb") << Korean
        << QStringLiteral("어영보탐.. 저격 제외 딜러 한분")
        << QStringLiteral("英雄ハードのボス攻略、スナイパー以外の火力役をあと1人募集。") << Preserved;
    const auto lastPlayer = QStringLiteral("맹독 갈 아무나 [ 쉬움 ] 마지막 한 분!");
    QTest::newRow("last player after a difficulty marker") << Korean << lastPlayer
        << QStringLiteral("猛毒（イージー）、誰でも参加可、あと1人募集！") << Preserved;
    QTest::newRow("last player count cannot change") << Korean << lastPlayer
        << QStringLiteral("猛毒（イージー）、誰でも参加可、あと2人募集！") << Mismatch;
    QTest::newRow("last player count cannot disappear") << Korean << lastPlayer
        << QStringLiteral("猛毒（イージー）、誰でも参加可！") << Unverifiable;
    QTest::newRow("last player count cannot become runs") << Korean << lastPlayer
        << QStringLiteral("猛毒（イージー）、誰でも参加可、あと1周！") << Mismatch;
    QTest::newRow("last players with native Korean numerals") << Korean
        << QStringLiteral("서문 앞에서 마지막 두분 모셔요")
        << QStringLiteral("西門前であと2名募集") << Preserved;
    const auto gathering = QStringLiteral("영던 아무나 [쉬움] 마지막 한분 미션을 받고 모이는 중");
    QTest::newRow("native headcount before gathering details") << Korean << gathering
        << QStringLiteral("英雄イージー、あと1人募集。ミッションを受けて集合中") << Preserved;
    QTest::newRow("headcount before gathering details cannot change") << Korean << gathering
        << QStringLiteral("英雄イージー、あと3人募集。ミッションを受けて集合中") << Mismatch;
    QTest::newRow("native headcount before other details") << Korean
        << QStringLiteral("맹독 갈 아무나 마지막 두 분 북문 앞에서 만나자")
        << QStringLiteral("猛毒にあと2人。北門前で会おう") << Preserved;
    QTest::newRow("numeric minutes before departure") << Korean
        << QStringLiteral("아무나 [쉬움] 마지막 1분 뒤에 출발")
        << QStringLiteral("誰でも可（イージー）、あと1分で出発") << Preserved;
    QTest::newRow("last player with a numeric count in open recruitment") << Korean
        << QStringLiteral("영던 아무나 [쉬움] 마지막 1분 (5/6)")
        << QStringLiteral("英雄（イージー）、あと1人募集（5/6人）") << Preserved;
    QTest::newRow("final minute is not a player") << Korean
        << QStringLiteral("마지막 1분") << QStringLiteral("最後の1分") << Preserved;
    QTest::newRow("final minute cannot become a player") << Korean
        << QStringLiteral("마지막 1분") << QStringLiteral("最後の1人") << Mismatch;
    QTest::newRow("minutes after a group label are not a headcount") << Korean
        << QStringLiteral("동굴에 가실 분 2분 뒤에 오세요.")
        << QStringLiteral("洞窟に行く方、2分後に来てください。") << Preserved;
    QTest::newRow("minutes after a role are not a headcount") << Korean
        << QStringLiteral("힐러님, 2분 뒤에 오세요.")
        << QStringLiteral("回復役さん、2分後に来てください。") << Preserved;
    QTest::newRow("alternative waiting times are not a headcount") << Korean
        << QStringLiteral("가실 분 3분 또는 5분 뒤에 광장으로 오세요.")
        << QStringLiteral("行く方は3分か5分後に広場に来てください。") << Preserved;
    QTest::newRow("changed party status") << Korean << QStringLiteral("광장에서 모여요 (3/6).")
        << QStringLiteral("広場で集合しましょう（4/6人）。") << Mismatch;
    QTest::newRow("omitted party status") << Korean << QStringLiteral("광장에서 모여요 (3/6).")
        << QStringLiteral("広場で集合しましょう。") << Mismatch;
    QTest::newRow("Traditional Chinese item counter") << Chinese << QStringLiteral("請帶兩瓶回復藥到北門。")
        << QStringLiteral("回復薬を2本持って北門に来てください。") << Preserved;
    QTest::newRow("Traditional Chinese role and party size") << Chinese
        << QStringLiteral("還缺一位坦克（4/6）。")
        << QStringLiteral("タンクがあと1人必要です（4/6人）。") << Preserved;
    QTest::newRow("Traditional Chinese count changed") << Chinese << QStringLiteral("請帶兩瓶回復藥。")
        << QStringLiteral("回復薬を3本持ってきてください。") << Mismatch;
    QTest::newRow("Traditional Chinese people count confused with items") << Chinese
        << QStringLiteral("還缺兩位隊友。") << QStringLiteral("仲間があと2個必要です。") << Mismatch;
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
