#pragma once

#include "chat_rules.h"

#include <QStringView>

#include <optional>

namespace cact {

enum class QuantityCheck { Preserved, Mismatch, Unverifiable };

// A terminal decoration can follow a party size while ratio and percentage separators remain significant.
inline constexpr QStringView PartySizeDecoration =
    uR"((?:(?![/%+=])[\h\p{Pc}\p{Pd}\p{Po}\p{S}\x{200D}\x{FE0E}\x{FE0F}])*)";
inline constexpr QStringView EnglishSlotReservation =
    uR"((?:(?:of\h+(?:the\h+)?)?(?:slots?|spots?)\h+(?:(?:is|are)\h+)?)?reserved\b)";
inline constexpr QStringView RecruitmentContact =
    uR"((?:add\h+me|(?:whisper|dm|pm|message|contact)\h+me|apply(?:\h+to\h+join)?|send\h+me\h+(?:a\h+)?(?:(?:party|join)\h+)?request|신청(?:\h*(?:해\h*)?주세요)?|귓(?:말|속말)?(?:\h*주세요)?)(?:\h+if\h+interested)?)";
inline const QString &englishRecruitmentRolePattern() { return chatRules().englishRoles; }
inline constexpr QStringView EnglishRecruitmentRequest = uR"((?:need|looking\h+for|lf))";
inline constexpr QStringView EnglishOwnRole = uR"((?:i['’]?m|i\h+am)\h+(?:an?\h+)?)";
inline constexpr QStringView KoreanRecruitmentInvitation =
    uR"((?:모십니다|모[셔서][요여]|오세[요여]|구합니다|구해요|모집합니다|모집해요))";
inline constexpr QStringView KoreanRecruitmentAlternative = uR"((?:혹은|또는|아니면))";
inline constexpr QStringView KoreanEasyDifficulty = uR"((?:쉬움|\[\h*쉬움\h*\]))";
inline const QString &koreanOpenRecruitmentPattern()
{
    static const auto pattern = QStringLiteral(R"(아무나(?:\h*%1)?(?:\h*마지막)?)").arg(KoreanEasyDifficulty);
    return pattern;
}
inline const QString &koreanRecruitmentRolePattern() { return chatRules().koreanRoles; }
inline constexpr QStringView KoreanRecruitmentHeadcount =
    uR"((?:[1-9][0-9]?|한|두|세|네|다섯|여섯|일곱|여덟|아홉))";

[[nodiscard]] std::optional<int> koreanCount(QStringView text);

// Checks the supported quantities in an incoming English or Korean message against its Japanese translation.
[[nodiscard]] QuantityCheck checkTranslationQuantities(QStringView original, TranslationLanguage source,
                                                       QStringView translated);

} // namespace cact
