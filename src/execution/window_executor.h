#pragma once

#include "executor.h"

#include <memory>

namespace slate {

// Reads every row of `child`, then returns them in the same order with a column
// added for each window function.
std::unique_ptr<Executor> MakeWindowExecutor(std::unique_ptr<Executor> child,
                                             const LogicalWindow* plan, const Schema* schema,
                                             const ExecutionContext& context, size_t group_keys);

}  // namespace slate
