// Window functions: SUM(x) OVER (PARTITION BY ... ORDER BY ...) and its like.
#include "../common/macros.h"
#include "binder.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

namespace slate {
namespace {

struct Spec {
  std::string_view name;
  WindowFunction kind;
  size_t min_arguments;
  size_t max_arguments;
};
constexpr Spec kSpecs[] = {
    {"row_number", WindowFunction::kRowNumber, 0, 0},
    {"rank", WindowFunction::kRank, 0, 0},
    {"dense_rank", WindowFunction::kDenseRank, 0, 0},
    {"percent_rank", WindowFunction::kPercentRank, 0, 0},
    {"cume_dist", WindowFunction::kCumeDist, 0, 0},
    {"ntile", WindowFunction::kNtile, 1, 1},
    {"lag", WindowFunction::kLag, 1, 3},
    {"lead", WindowFunction::kLead, 1, 3},
    {"first_value", WindowFunction::kFirstValue, 1, 1},
    {"last_value", WindowFunction::kLastValue, 1, 1},
    {"nth_value", WindowFunction::kNthValue, 2, 2},
};

Status BindError(std::string message) {
  return Status{StatusCode::kBindError, std::move(message)};
}

std::string Lower(std::string_view text) {
  std::string out{text};
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

bool IsAggregate(const std::string& name) {
  return name == "count" || name == "sum" || name == "avg" || name == "min" || name == "max";
}

}  // namespace

const char* WindowFunctionName(WindowFunction function) noexcept {
  for (const Spec& spec : kSpecs) {
    if (spec.kind == function) return spec.name.data();
  }
  return "aggregate";
}

Result<LogicalWindow::Function> Binder::DescribeWindowFunction(const FunctionCallExpr* expr) {
  const std::string name = Lower(expr->name);
  LogicalWindow::Function function;
  if (expr->distinct) return BindError("DISTINCT is not supported in a window function");
  if (IsAggregate(name)) {
    SLATE_ASSIGN_OR_RETURN(function.aggregate, DescribeAggregate(expr));
    if (function.aggregate.argument != nullptr) {
      function.arguments.push_back(function.aggregate.argument);
    }
    function.type = function.aggregate.type;
    return function;
  }

  const auto* spec = std::find_if(std::begin(kSpecs), std::end(kSpecs),
                                  [&](const Spec& candidate) { return candidate.name == name; });
  if (spec == std::end(kSpecs)) return BindError("no such window function: " + name);
  if (expr->star || expr->arguments.size() < spec->min_arguments ||
      expr->arguments.size() > spec->max_arguments) {
    return BindError("wrong number of arguments to " + name);
  }
  function.kind = spec->kind;
  for (const Expr* argument : expr->arguments) {
    SLATE_ASSIGN_OR_RETURN(BoundExpr* bound, BindExpr(argument));
    function.arguments.push_back(bound);
  }
  const auto want_integer = [&](size_t i) -> Status {
    if (i >= function.arguments.size()) return Status::Ok();
    const TypeId type = function.arguments[i]->type;
    if (type == TypeId::kInteger || type == TypeId::kBigInt || type == TypeId::kInvalid) {
      return Status::Ok();
    }
    return BindError(name + " counts rows with an integer, got " + TypeName(type));
  };

  switch (function.kind) {
    case WindowFunction::kPercentRank:
    case WindowFunction::kCumeDist:
      function.type = TypeId::kDouble;
      break;
    case WindowFunction::kNtile:
      SLATE_RETURN_IF_ERROR(want_integer(0));
      function.type = TypeId::kBigInt;
      break;
    case WindowFunction::kLag:
    case WindowFunction::kLead:
      SLATE_RETURN_IF_ERROR(want_integer(1));
      function.type = function.arguments[0]->type;
      if (function.arguments.size() == 3) {
        BoundExpr* fallback = function.arguments[2];
        SLATE_RETURN_IF_ERROR(ConvertLiteral(function.type, fallback));
        const TypeId common = CommonType(function.type, fallback->type);
        if (common == TypeId::kInvalid && function.type != TypeId::kInvalid &&
            fallback->type != TypeId::kInvalid) {
          return BindError(name + " cannot mix " + TypeName(function.type) + " and " +
                           TypeName(fallback->type));
        }
        function.type = common;
      }
      break;
    case WindowFunction::kNthValue:
      SLATE_RETURN_IF_ERROR(want_integer(1));
      function.type = function.arguments[0]->type;
      break;
    case WindowFunction::kFirstValue:
    case WindowFunction::kLastValue:
      function.type = function.arguments[0]->type;
      break;
    default:
      function.type = TypeId::kBigInt;
      break;
  }
  return function;
}

Result<BoundExpr*> Binder::BindWindowFunction(const FunctionCallExpr* expr) {
  const std::string name{expr->name};
  if (windows_.inside || in_aggregate_argument_) {
    return BindError("window function " + name + " cannot be inside another function that "
                     "reads many rows");
  }
  if (windows_.op == nullptr) {
    return BindError("window function " + name + " is only allowed in the select list and "
                     "ORDER BY of a query");
  }

  const std::string form = ToSExpression(expr);
  const auto same = std::find(windows_.function_forms.begin(), windows_.function_forms.end(), form);
  const auto index = static_cast<size_t>(same - windows_.function_forms.begin());
  if (same == windows_.function_forms.end()) {
    windows_.inside = true;
    auto described = DescribeWindowFunction(expr);
    LogicalWindow::Window window;
    std::string window_form;
    Status status = described.status();
    for (const Expr* key : expr->over->partition_by) {
      if (!status.ok()) break;
      auto bound = BindExpr(key);
      status = bound.status();
      if (status.ok()) window.partition_by.push_back(bound.value());
      window_form += ToSExpression(key) + ",";
    }
    window_form += ";";
    for (const OrderByItem& item : expr->over->order_by) {
      if (!status.ok()) break;
      auto bound = BindExpr(item.expr);
      status = bound.status();
      if (status.ok()) {
        window.order_by.push_back(LogicalSort::SortKey{bound.value(), item.descending});
      }
      window_form += ToSExpression(item.expr) + (item.descending ? " desc," : ",");
    }
    LogicalWindow::Function function;
    if (status.ok()) function = std::move(described).value();
    function.frame = expr->over->frame;
    for (const auto& [offset, out] : {std::pair{function.frame.start_offset, &function.start_offset},
                                      std::pair{function.frame.end_offset, &function.end_offset}}) {
      if (!status.ok() || offset == nullptr) continue;
      auto bound = BindExpr(offset);
      status = bound.status();
      if (!status.ok()) continue;
      auto number = ConstantInteger(bound.value());
      if (!number.ok()) {
        status = BindError("a window's frame counts rows with a constant integer, 0 or more");
        continue;
      }
      *out = number.value();
    }
    windows_.inside = false;
    SLATE_RETURN_IF_ERROR(status);

    const auto known = std::find(windows_.window_forms.begin(), windows_.window_forms.end(),
                                 window_form);
    function.window = static_cast<size_t>(known - windows_.window_forms.begin());
    if (known == windows_.window_forms.end()) {
      windows_.window_forms.push_back(window_form);
      windows_.op->windows.push_back(std::move(window));
    }
    windows_.op->functions.push_back(std::move(function));
    windows_.function_forms.push_back(form);
  }

  const LogicalWindow::Function& function = windows_.op->functions[index];
  auto* reference = Make<BoundColumnRef>(BoundExprType::kColumnRef, function.type);
  reference->column_index = static_cast<column_id_t>(index);
  reference->name = "window";
  reference->nullable = !(function.kind == WindowFunction::kRowNumber ||
                          function.kind == WindowFunction::kRank ||
                          function.kind == WindowFunction::kDenseRank);
  windows_.references.push_back(reference);
  return static_cast<BoundExpr*>(reference);
}

}  // namespace slate
