#pragma once

#include "translation_backend.h"

#include <QStringView>

namespace cact {

enum class QuantityCheck { Preserved, Mismatch, Unverifiable };

// Checks the supported quantities in an incoming English or Korean message against its Japanese translation.
[[nodiscard]] QuantityCheck checkTranslationQuantities(QStringView original, TranslationLanguage source,
                                                       QStringView translated);

} // namespace cact
