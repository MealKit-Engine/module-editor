#pragma once

// The command palette's matching (letters in order with gaps, Korean initial consonants) is MkKit's (mkkit/FuzzyMatch.h):
// the editor and the suite tools match the same way. Header only, so unit tests use it without the editor.
#include <mkkit/FuzzyMatch.h>

namespace mealkit::editor {

using mkkit::fuzzyScore;

} // namespace mealkit::editor
