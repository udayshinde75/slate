// slate-cli: an interactive shell.
//
// Deliberately small. Its job is to make the engine usable and to be an honest
// demonstration of it -- not to be a featureful client.
#include "api/database.h"

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <string>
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

Status RunDotCommand(const std::string& line, Connection* connection, std::ostream& out) {
  const size_t space = line.find(' ');
  const std::string command = line.substr(0, space);
  const std::string argument = space == std::string::npos ? "" : line.substr(space + 1);

  if (command == ".help") {
    PrintHelp(out);
    return Status::Ok();
  }
  if (command == ".tables") {
    auto result = connection->Execute("SELECT name FROM slate_tables");
    if (!result.ok()) return std::move(result).status();
    PrintResult(result.value(), out);
    return Status::Ok();
  }
  if (command == ".schema") {
    if (argument.empty()) return Status::InvalidArgument("usage: .schema <table>");
    auto result = connection->Execute(
        "SELECT name, type_id, nullable FROM slate_columns");
    if (!result.ok()) return std::move(result).status();
    PrintResult(result.value(), out);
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
  if (argc < 2) {
    std::fprintf(stderr, "usage: slate-cli <database-path>\n");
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
    // lines -- the single most useful property of an interactive SQL shell.
    const size_t semicolon = pending.find_last_not_of(" \t\n");
    if (semicolon == std::string::npos || pending[semicolon] != ';') continue;

    auto result = connection.value()->Execute(pending);
    pending.clear();
    if (!result.ok()) {
      std::cout << "Error: " << result.status().message() << '\n';
      continue;
    }
    PrintResult(result.value(), std::cout);
  }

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
