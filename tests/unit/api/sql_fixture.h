// A database in a directory of its own, and short ways to ask it things.
#pragma once

#include "api/database.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace slate {

namespace fs = std::filesystem;

class SqlTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_sql_" + std::to_string(::getpid()) + "_" +
            std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    Open();
  }
  void TearDown() override {
    Shut();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }
  void Open() {
    DatabaseOptions options;
    options.synchronous = false;
    auto database = Database::Open(dir_ / "s.slate", options);
    ASSERT_TRUE(database.ok()) << database.status().ToString();
    database_ = std::move(database).value();
    connection_ = database_->Connect().value();
  }
  void Shut() {
    connection_.reset();
    database_.reset();
  }

  void Ok(const std::string& sql) {
    auto result = connection_->Execute(sql);
    ASSERT_TRUE(result.ok()) << sql.substr(0, 120) << ": " << result.status().ToString();
  }
  // Rows as "a|b;c|d", or the error in angle brackets.
  std::string Run(const std::string& sql, const std::vector<Value>& parameters = {}) {
    auto result = connection_->Execute(sql, parameters);
    if (!result.ok()) return "<" + result.status().ToString() + ">";
    std::string out;
    for (const Row& row : result.value().rows) {
      if (!out.empty()) out += ';';
      for (size_t i = 0; i < row.values.size(); ++i) {
        if (i > 0) out += '|';
        out += row.values[i].IsNull() ? "NULL" : row.values[i].ToString();
      }
    }
    return out;
  }
  // Expects an error whose text contains `part`.
  void Fails(const std::string& sql, const std::string& part) {
    const std::string got = Run(sql);
    EXPECT_TRUE(got.starts_with("<")) << sql << " succeeded with: " << got;
    EXPECT_NE(got.find(part), std::string::npos) << sql << ": " << got;
  }

  fs::path dir_;
  std::unique_ptr<Database> database_;
  std::unique_ptr<Connection> connection_;
};

}  // namespace slate
