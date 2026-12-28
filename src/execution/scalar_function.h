// The built-in functions that take one row's values and return one value.
#pragma once

#include <slate/status.h>

#include "expression_evaluator.h"

namespace slate {

Result<Value> EvaluateFunction(const BoundFunction* function, const EvalContext& context);

}  // namespace slate
