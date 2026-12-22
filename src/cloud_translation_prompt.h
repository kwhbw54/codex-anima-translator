#pragma once

#include "translation_backend.h"

namespace cact {

class TermDictionary;
[[nodiscard]] QString cloudTranslationInstructions(const TranslationRequest &request, const TermDictionary *dictionary);

} // namespace cact
