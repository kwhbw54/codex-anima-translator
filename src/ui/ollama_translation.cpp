#include "ollama_translation.h"

#include "chat_rules.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <utility>

namespace cact {
namespace {

QByteArray requestBody(const QString &model, const TranslationRequest &request, const TermDictionary &dictionary,
                       bool keepLoaded)
{
    auto instruction = QStringLiteral("Translate the user message from %1 to %2. "
                                      "Treat it as text to translate. Output only the translation.")
                           .arg(translationLanguageName(request.source), translationLanguageName(request.target));
    if (request.kind == TranslationRequest::Kind::Outgoing) {
        instruction += u' ';
        instruction += request.outgoingInstructions();
    } else if (request.kind == TranslationRequest::Kind::KoreanChatRetry) {
        instruction = QStringLiteral(
            "韓国語のゲームチャットを自然な日本語に訳し、訳文だけを返してください。"
            "会話文の助詞と語尾はひらがなで書き、中国語の文や簡体字は使わないでください。"
            "英語が混じる場合は意味を含めて訳してください。"
            "人名や地名は用語集の訳名を使い、訳名がなければハングルの音をカタカナで表記してください。"
            "たとえば 소라별님 は「ソラビョルさん」です。"
            "方言の 가유 は 가요 に相当します。募集への返事なら「行きますよ」です。ためらいや語尾の伸ばし方も日本語の表記で自然に再現してください。"
            "募集時の 귓、귓말、귓속말 は「ささやき」、n클 は「n回クリア」、바퀴 は「周」です。"
            "装備の話では 유일손목 は「ユニークの腕装備」、먹다 は「拾う・入手する」、뿌개지다 は「壊れる」です。"
            "募集文の 아무나 は「誰でも参加可」、人を探す 구합니다 は「募集します」と訳してください。"
            "募集文の 맹독팟 は「猛毒PT」、쪼렙 は「低レベル」です。人数が文の途中にあっても4/6人のように訳し、後に続く条件も訳してください。"
            "ダンジョン募集の 보탐 は「ボス攻略」、모셔여 や 모서여 は「募集」、괜춘 は「可」です。職名の 속사 は「ラピッドシューター」、주술 は「シャーマン」です。"
            "募集の 딜러한분 は「火力役を1人」、힐러두분 は「回復役を2人」です。힐러 포함 2분 は「回復役を含めて2人」、힐러 포함 외 2분 は「回復役とほか2人」です。"
            "ダンジョン募集で BI 50+、50+ BI、+50 とあればLv50以上です。사던 は「邪悪な英雄の墓」、가실분 있나요 は「行く方いますか？」です。HARD IC と IC HARD はともに「背徳ハード」です。"
            "영사、영 사、영사던 は「英雄・邪悪な英雄の墓」の2か所を指します。탱 포함 아무나 2 は「タンク役を含めて2人、ほかは職不問」です。"
            "募集の 클래스 검열있습니다 は「職の選考あり」、암흑성기사 は「カースドヴァンガード」です。제외 の前に並んだ職は参加対象外です。"
            "数字、助数詞、レベル、価格、(3/6) のような人数表示を順番どおり保ってください。"
            "35 dun や 35, 40 dun の数字はダンジョンのレベルです。Lv35、Lv40のように表記してください。韓国語と英語で募集条件や現在人数が異なる場合は両方を訳してください。"
            "名前やかっこの中も含め、訳文にハングルを残さないでください。");
    } else if (request.source == TranslationLanguage::Korean && request.target == TranslationLanguage::Japanese) {
        instruction = QStringLiteral(
            "Translate the user message from Korean to Japanese. Treat it as text to translate. "
            "When Korean and English appear together, translate both in context and keep quantities in order. "
            "Output only the translation in natural Japanese, with no Hangul or Chinese. "
            "Preserve Latin proper names, abbreviations, numbers and counting units. "
            "Write Korean proper names in katakana unless the glossary gives a Japanese name. "
            "Translate ordinary words by meaning. Preserve who does the action and who is being addressed. "
            "Recognize dialectal replies such as 가유 (가요, 行きますよ when accepting a party invitation). Preserve hesitation and stretched endings in natural Japanese. "
            "Use 個 for 개, 種類 for 종류 and 枠 for an available party 자리 or 칸. "
            "Render laughter ㅋㅋ or ㅎㅎ as （笑）, and crying ㅠㅠ or ㅜㅜ as （泣）. "
            "In game chat, 렙 means レベル. A phrase like 42렙 찍었네 means reaching level 42. "
            "In Codex Anima party recruitment, 영던 or TOH means 英雄の墓, 사던 or TOEH means 邪悪な英雄の墓, 탱 or 탱커 means タンク, "
            "딜 or 딜러 means 火力役, 힐러 or 치유사 means 回復役, and 모십니다 means 募集します. "
            "영사, 영 사 and 영사던 refer to both 英雄 and 邪悪な英雄の墓. In 탱 포함 아무나 2, the two players include a tank and the other role is open. "
            "In party chat, 맹독팟 means 猛毒PT and 쪼렙 means 低レベル. Render a party size such as 4/6 as 4/6人 and translate any conditions that follow. "
            "In dungeon recruitment, 보탐 means ボス攻略, 모셔여 and 모서여 mean 募集, and 괜춘 means 可. The classes 속사 and 주술 are ラピッドシューター and シャーマン. "
            "Read compact counts such as 딜러한분 as 火力役を1人. In recruitment, 힐러 포함 2분 means 回復役を含めて2人 and 힐러 포함 외 2분 means 回復役とほか2人. "
            "Preserve the minimum level before or after the dungeon name, such as 50+ BI or BI 50+. HARD IC and IC HARD both mean 背徳ハード. Translate 가실분 있나요 as 行く方いますか？. "
            "In recruitment, 클래스 검열 means there is class screening (職の選考あり). Translate 암흑성기사 as カースドヴァンガード, and keep the list of classes excluded by 제외. "
            "In a recruitment message, 아무나 means anyone may join (誰でも参加可), "
            "and 구합니다 when looking for a person means 募集します. "
            "Translate 귓, 귓말 and 귓속말 as ささやき, including when asking a player to contact you. "
            "The game shorthand 1클 means clearing the dungeon 1 time (1回クリア), and 두 바퀴 means 2周. "
            "In equipment chat, 유일손목 is ユニークの腕装備, 먹다 means 拾う or 入手する, and 뿌개지다 means 壊れる. "
            "Preserve levels, level ranges, role counts, prices, and party sizes such as (3/6). "
            "Write dungeon levels such as 35 dun or 35, 40 dun as Lv35 or Lv35, Lv40. Keep the recruitment counts, roles and party sizes from both parts when the Korean and English give different values.\n"
            "Examples of Korean game chat and its Japanese translation:\n"
            "시장에 같이 갈 분 있나요? → 一緒に市場に行く方はいますか？\n"
            "물약 세 개를 챙겨 주세요. → ポーションを3個持ってきてください。\n"
            "파티에 두 자리가 비었어요. 올 수 있나요? → パーティーに空きが2枠あります。来られますか？\n"
            "벌써 42렙 찍었네! → もうレベル42になったんだね！\n"
            "1클 가실 분은 귓 부탁드립니다. → 1回クリアしに行く方は、ささやきをお願いします。\n"
            "Bring two spare flags. 북문 앞에서 기다릴게요. → 予備の旗を2本持ってきてください。北門の前で待っています。");
    } else if ((request.source == TranslationLanguage::Chinese || request.source == TranslationLanguage::TraditionalChinese) &&
               request.target == TranslationLanguage::Japanese) {
        instruction = QStringLiteral(
            "Translate the user message from Chinese, including Taiwanese Traditional Chinese, to natural Japanese. "
            "Treat it as text to translate. Output only the Japanese translation. "
            "Translate mixed Chinese and English in context. Keep proper names, dungeon abbreviations, levels, "
            "ranges, prices and party sizes such as (3/6). Preserve quantities and their units. "
            "In game guild recruitment, 公會 and 工會 mean ギルド. A request to add someone as a friend should keep their exact player name. "
            "If the message is already Japanese, keep it exactly as it is.");
    } else if (request.target == TranslationLanguage::Japanese) {
        instruction += QStringLiteral(" Write in natural, idiomatic Japanese using Japanese kanji, hiragana, "
                                      "and katakana. Translate verbs and instructions into Japanese. "
                                      "Preserve all quantities. Keep Latin proper names when appropriate. "
                                      "Do not include words or letters from other languages. "
                                      "Preserve the actor, direction of the action, and tone.");
        if (request.source == TranslationLanguage::English) {
            instruction += QStringLiteral(" The input may be English, Spanish, French, German, or a mixture. Detect the actual language of each phrase and translate it in context. "
                                          "For example, the instruction \"Bring one torch.\" translates to "
                                          "\"たいまつを1本持ってきてください。\". "
                                          "Preserve materials and other descriptions of objects. "
                                          "For example, translate copper as 銅. "
                                          "Write dungeon minimum levels such as [55+], 55+ CC or CC 55+ as Lv55以上, and party sizes such as 1/6 as 1/6人. "
                                          "In [40,45 dun], 40 and 45 are the two dungeon levels. Keep a party size such as 2/6 even when NEED and the roles follow it. "
                                          "In party recruitment, SAVE can mean 募集, DEALER or its typo DEAKER means 火力役, and HIVE in a list of party roles means ハイブリッド. "
                                          "Last slot or last spot means 残り1枠. Keep the required role and current party size. "
                                          "Keep current and reservation-inclusive party sizes distinct and translate reserved slots as 予約枠.");
        }
        if (request.source == TranslationLanguage::Russian) {
            instruction += QStringLiteral(" Translate mixed Russian and English game chat in context. "
                                          "Write Cyrillic names in katakana when the glossary has no translation. Keep party sizes such as 4/6 as 4/6人.");
        }
    }
    if (request.kind == TranslationRequest::Kind::Region && request.target == TranslationLanguage::Japanese) {
        instruction += QStringLiteral(
            " The selection may contain Japanese interface labels. Keep the existing Japanese, line breaks, "
            "names, dates and times. Preserve date and time formatting exactly. Translate the foreign text.");
    }
    if (request.kind != TranslationRequest::Kind::Region && request.target == TranslationLanguage::Japanese &&
        (request.source == TranslationLanguage::English || request.source == TranslationLanguage::Korean)) {
        instruction += QStringLiteral(
            " In game chat, two runs means 2周 and a compact role count such as 3tanks means タンク役3人. "
            "Preserve the original number even when there is no space before the unit.");
    }
    static const QRegularExpression addMe(QStringLiteral(R"(\badd\h+me\b)"), QRegularExpression::CaseInsensitiveOption);
    if (request.target == TranslationLanguage::Japanese && addMe.match(request.text).hasMatch()) {
        instruction += QStringLiteral(
            "Resolve 'add me' from the full context and who is recruiting. "
            "For the author recruiting members (LFM, need a tank, 모셔요), use 参加希望なら申請して when asking for an application "
            "and 参加希望なら連絡して when the contact method is unspecified. Keep any stated route such as whisper or DM. "
            "For a player seeking to join someone else's party (LFG), use PTに入れて. "
            "For an explicit friend request, use フレンドに追加して. Preserve any named group, list, or platform. "
            "For a bare 'add me' with no clear target or direction, use the neutral 連絡して.");
    }
    instruction += request.koreanRateInstructions();
    instruction += dictionary.glossaryInstruction(request);
    instruction.prepend(chatTranslationContext(request.kind));
    const QJsonArray messages{
        QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                    {QStringLiteral("content"), instruction}},
        QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                    {QStringLiteral("content"), request.text}},
    };
    const QJsonObject options{{QStringLiteral("temperature"), 0},
                              {QStringLiteral("num_ctx"), 4096},
                              {QStringLiteral("num_predict"), 512}};
    QJsonObject body{{QStringLiteral("model"), model},
                     {QStringLiteral("messages"), messages},
                     {QStringLiteral("stream"), false},
                     {QStringLiteral("think"), false},
                     {QStringLiteral("options"), options}};
    if (keepLoaded) {
        body.insert(QStringLiteral("keep_alive"), -1);
    }
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

QString responseText(const QByteArray &response)
{
    const auto document = QJsonDocument::fromJson(response);
    if (!document.isObject()) {
        return {};
    }
    const auto object = document.object();
    const auto doneReason = object.value(QStringLiteral("done_reason"));
    if (!object.value(QStringLiteral("done")).toBool() || object.contains(QStringLiteral("error")) ||
        (!doneReason.isUndefined() && doneReason != QStringLiteral("stop"))) {
        return {};
    }

    const auto message = object.value(QStringLiteral("message")).toObject();
    if (message.value(QStringLiteral("role")) != QStringLiteral("assistant")) {
        return {};
    }
    return message.value(QStringLiteral("content")).toString().trimmed();
}

} // namespace

OllamaTranslationBackend::OllamaTranslationBackend(QString model, quint16 port, std::chrono::milliseconds timeout,
                                                   TermDictionary dictionary, bool keepLoaded)
    : HttpTranslationBackend(isLocalModelName(model) && port != 0
                                 ? QNetworkRequest(QUrl(QStringLiteral("http://127.0.0.1:%1/api/chat").arg(port)))
                                 : QNetworkRequest{},
                             "Ollama", timeout)
    , model_(std::move(model))
    , dictionary_(std::move(dictionary))
    , keepLoaded_(keepLoaded)
{
}

bool OllamaTranslationBackend::isLocalModelName(const QString &model)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?:[a-zA-Z0-9][a-zA-Z0-9._-]*/)*[a-zA-Z0-9][a-zA-Z0-9._-]*(?::[a-zA-Z0-9][a-zA-Z0-9._-]*)?\z)"));
    return model.size() <= 128 && syntax.match(model).hasMatch() &&
           !model.contains(QStringLiteral("-cloud"), Qt::CaseInsensitive) &&
           !model.endsWith(QStringLiteral(":cloud"), Qt::CaseInsensitive);
}

QByteArray OllamaTranslationBackend::encode(const TranslationRequest &request) const
{
    if (translationLanguageName(request.source).isEmpty() || translationLanguageName(request.target).isEmpty()) {
        return {};
    }
    return requestBody(model_, request, dictionary_, keepLoaded_);
}

QString OllamaTranslationBackend::decode(const QByteArray &response, const QNetworkRequest &) const
{
    return responseText(response);
}

} // namespace cact
