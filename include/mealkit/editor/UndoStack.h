#pragma once

// Undo for panels that keep a document as text snapshots (tuning, tables, feedback): MkKit's stack (mkkit/UndoStack.h),
// the same one the suite tools use. mark() when the data changes, settle() each frame after drawing, reset() for a
// document that was just read or rebuilt.
#include <mkkit/UndoStack.h>

namespace mealkit::editor {

using mkkit::UndoStack;

} // namespace mealkit::editor
