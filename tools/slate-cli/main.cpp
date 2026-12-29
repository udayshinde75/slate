// slate-cli: an interactive shell.
//
// Deliberately small. Its job is to make the engine usable and to be an honest
// demonstration of it -- not to be a featureful client.
#include "api/database.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace slate {
namespace {

// Renders a result set as an aligned table. Column widths come from the data,
// so output stays readable without a terminal library.
void PrintResult(const QueryResult& result, std::ostream& out) {
  if (!result.has_result_set) {
    out << result.rows_affected << " row(s) affected\n";
    return;
  }
  if (result.column_names.empty()) return;

  std::vector<size_t> widths;
  for (const std::string& name : result.column_names) widths.push_back(name.size());
  for (const Row& row : result.rows) {
    for (size_t i = 0; i < row.values.size() && i < widths.size(); ++i) {
      const size_t length = row.values[i].IsNull() ? 4 : row.values[i].ToString().size();
      widths[i] = std::max(widths[i], length);
    }
  }

  auto separator = [&] {
    out << '+';
    for (const size_t width : widths) out << std::string(width + 2, '-') << '+';
    out << '\n';
  };

  separator();
  out << '|';
  for (size_t i = 0; i < result.column_names.size(); ++i) {
    out << ' ' << result.column_names[i]
        << std::string(widths[i] - result.column_names[i].size(), ' ') << " |";
  }
  out << '\n';
  separator();

  for (const Row& row : result.rows) {
    out << '|';
    for (size_t i = 0; i < widths.size(); ++i) {
      const std::string text =
          i < row.values.size() ? (row.values[i].IsNull() ? "NULL" : row.values[i].ToString())
                                : "";
      out << ' ' << text << std::string(widths[i] - text.size(), ' ') << " |";
    }
    out << '\n';
  }
  separator();
  out << result.rows.size() << " row(s)\n";
}

void PrintHelp(std::ostream& out) {
  out << "Commands:\n"
      << "  .help              this message\n"
      << "  .tables            list tables\n"
      << "  .schema <table>    show a table's columns\n"
      << "  .explain <sql>     show the plan without running it\n"
      << "  .quit              exit\n"
      << "\nSQL statements end with a semicolon and may span lines.\n";
}

// Removes the first complete statement, up to and including its semicolon, from
// `pending` and returns it; empty when there is none yet. A semicolon inside
// quotes or a comment ends nothing.
std::string TakeStatement(std::string* pending) {
  const std::string& text = *pending;
  char quote = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (quote != 0) {
      if (c == quote) quote = 0;   // '' closes and opens again, which is the same
    } else if (c == '\'' || c == '"') {
      quote = c;
    } else if (c == '-' && i + 1 < text.size() && text[i + 1] == '-') {
      while (i < text.size() && text[i] != '\n') ++i;
    } else if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
      const size_t end = text.find("*/", i + 2);
      if (end == std::string::npos) return "";
      i = end + 1;
    } else if (c == ';') {
      std::string statement = text.substr(0, i + 1);
      pending->erase(0, i + 1);
      return statement;
    }
  }
  return "";
}

// Nothing but white space, stray semicolons and comments.
bool IsBlank(std::string_view text) {
  for (size_t i = 0; i < text.size(); ++i) {
    if (text.substr(i).starts_with("--")) {
      while (i < text.size() && text[i] != '\n') ++i;
    } else if (text.substr(i).starts_with("/*")) {
      const size_t end = text.find("*/", i + 2);
      if (end == std::string_view::npos) return false;
      i = end + 1;
    } else if (std::isspace(static_cast<unsigned char>(text[i])) == 0 && text[i] != ';') {
      return false;
    }
  }
  return true;
}

Status RunDotCommand(const std::string& line, Connection* connection, std::ostream& out) {
  const size_t space = line.find(' ');
  const std::string command = line.substr(0, space);
  const std::string argument = space == std::string::npos ? "" : line.substr(space + 1);

  if (command == ".help") {
    PrintHelp(out);
    return Status::Ok();
  }
  if (command == ".tables") {
    auto result = connection->Execute("SELECT name, 'table' AS type FROM slate_tables UNION ALL "
                                      "SELECT name, 'view' FROM slate_views");
    if (!result.ok()) return std::move(result).status();
    PrintResult(result.value(), out);
    return Status::Ok();
  }
  if (command == ".schema") {
    if (argument.empty()) return Status::InvalidArgument("usage: .schema <table>");
    const std::vector<Value> name{Value::Varchar(argument)};
    auto result = connection->Execute(
        "SELECT c.name, c.type_id, c.max_length, c.nullable, c.default_value "
        "FROM slate_columns c JOIN slate_tables t ON t.table_oid = c.table_oid "
        "WHERE LOWER(t.name) = LOWER(?) ORDER BY c.ordinal",
        name);
    if (!result.ok()) return std::move(result).status();
    if (result.value().rows.empty()) {
      auto view = connection->Execute(
          "SELECT definition FROM slate_views WHERE LOWER(name) = LOWER(?)", name);
      if (!view.ok()) return std::move(view).status();
      if (view.value().rows.empty()) return Status::NotFound("no such table: " + argument);
      out << view.value().rows[0].values[0].ToString() << ";\n";
      return Status::Ok();
    }
    QueryResult shown;
    shown.has_result_set = true;
    shown.column_names = {"column", "type", "nullable", "default"};
    for (const Row& column : result.value().rows) {
      const std::string type =
          TypeText(static_cast<TypeId>(column.values[1].AsInteger()),
                   static_cast<uint32_t>(column.values[2].AsInteger()));
      Row row;
      row.values.push_back(row.Own(column.values[0].AsString()));
      row.values.push_back(row.Own(type));
      row.values.push_back(row.Own(column.values[3].AsBoolean() ? "yes" : "no"));
      row.values.push_back(column.values[4].IsNull() ? Value{}
                                                     : row.Own(column.values[4].AsString()));
      shown.rows.push_back(std::move(row));
    }
    PrintResult(shown, out);
    return Status::Ok();
  }
  if (command == ".explain") {
    if (argument.empty()) return Status::InvalidArgument("usage: .explain <sql>");
    auto plan = connection->Explain(argument);
    if (!plan.ok()) return std::move(plan).status();
    out << plan.value() << '\n';
    return Status::Ok();
  }
  return Status::InvalidArgument("unknown command: " + command + " (try .help)");
}

int Main(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--version") {
    std::printf("slate %d.%d.%d\n", kVersionMajor, kVersionMinor, kVersionPatch);
    return 0;
  }
  if (argc < 2 || argv[1][0] == '-') {   // an option is not a file to create
    std::fprintf(stderr, "usage: slate-cli <database-path>\n       slate-cli --version\n");
    return 2;
  }

  auto database = Database::Open(argv[1]);
  if (!database.ok()) {
    std::fprintf(stderr, "cannot open %s: %s\n", argv[1],
                 database.status().ToString().c_str());
    return 1;
  }
  auto connection = database.value()->Connect();
  if (!connection.ok()) {
    std::fprintf(stderr, "%s\n", connection.status().ToString().c_str());
    return 1;
  }

  std::cout << "slate " << argv[1] << "\nType .help for commands, .quit to exit.\n";

  std::string pending;
  std::string line;
  while (true) {
    // The continuation prompt is not decoration: it is how a user knows the
    // engine is waiting for a semicolon rather than hung.
    std::cout << (pending.empty() ? "slate> " : "   ...> ") << std::flush;
    if (!std::getline(std::cin, line)) break;

    if (pending.empty()) {
      if (line.empty()) continue;
      if (line == ".quit" || line == ".exit") break;
      if (line[0] == '.') {
        if (Status s = RunDotCommand(line, connection.value().get(), std::cout); !s.ok()) {
          std::cout << "Error: " << s.message() << '\n';
        }
        continue;
      }
    }

    pending += line;
    pending += '\n';
    // Statements are terminated by a semicolon, which is what lets them span
    // lines, and lets one line hold several.
    for (std::string sql = TakeStatement(&pending); !sql.empty(); sql = TakeStatement(&pending)) {
      if (IsBlank(sql)) continue;
      auto result = connection.value()->Execute(sql);
      if (!result.ok()) {
        std::cout << "Error: " << result.status().message() << '\n';
        continue;
      }
      PrintResult(result.value(), std::cout);
    }
    if (IsBlank(pending)) pending.clear();
  }
  // Input ended in the middle of a statement: say so rather than drop it unseen.
  if (!pending.empty()) std::cout << "Error: the last statement has no semicolon; not run\n";

  if (Status s = database.value()->Close(); !s.ok()) {
    std::fprintf(stderr, "close failed: %s\n", s.ToString().c_str());
    return 1;
  }
  std::cout << "\n";
  return 0;
}

}  // namespace
}  // namespace slate

int main(int argc, char** argv) { return slate::Main(argc, argv); }
