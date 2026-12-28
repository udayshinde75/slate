#include <slate/status.h>

#include <gtest/gtest.h>

#include "common/macros.h"

#include <string>
#include <utility>

namespace slate {
namespace {

TEST(Status, DefaultIsOkAndAllocatesNothing) {
  Status s;
  EXPECT_TRUE(s.ok());
  EXPECT_TRUE(static_cast<bool>(s));
  EXPECT_EQ(s.code(), StatusCode::kOk);
  EXPECT_TRUE(s.message().empty());
  EXPECT_EQ(s.ToString(), "OK");
  EXPECT_FALSE(s.IsFatal());
}

TEST(Status, CarriesCodeAndMessage) {
  Status s = Status::Corruption("bad checksum on page 42");
  EXPECT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kCorruption);
  EXPECT_EQ(s.message(), "bad checksum on page 42");
  EXPECT_EQ(s.ToString(), "Corruption: bad checksum on page 42");
  EXPECT_TRUE(s.IsFatal());
}

TEST(Status, FatalClassification) {
  EXPECT_TRUE(Status::Corruption("x").IsFatal());
  EXPECT_TRUE(Status::IoError("x").IsFatal());
  EXPECT_TRUE(Status::Internal("x").IsFatal());
  EXPECT_FALSE(Status::NotFound("x").IsFatal());
  EXPECT_FALSE(Status::InvalidArgument("x").IsFatal());
  EXPECT_FALSE(Status().IsFatal());
}

TEST(Status, CopyIsDeepAndIndependent) {
  Status a = Status::NotFound("gone");
  Status b = a;  // NOLINT(performance-unnecessary-copy-initialization)
  EXPECT_EQ(b.code(), StatusCode::kNotFound);
  EXPECT_EQ(b.message(), "gone");
  a = Status::Ok();
  EXPECT_TRUE(a.ok());
  EXPECT_EQ(b.message(), "gone");  // b unaffected
}

TEST(Status, MoveLeavesSourceUsable) {
  Status a = Status::IoError("disk on fire");
  Status b = std::move(a);
  EXPECT_EQ(b.code(), StatusCode::kIoError);
  EXPECT_TRUE(a.ok());  // NOLINT(bugprone-use-after-move) -- moved-from is OK
}

TEST(Status, SelfAssignmentIsSafe) {
  Status a = Status::NotFound("x");
  const Status& ref = a;
  a = ref;
  EXPECT_EQ(a.code(), StatusCode::kNotFound);
  EXPECT_EQ(a.message(), "x");
}

TEST(Status, WithContextPrependsAndKeepsCode) {
  Status s = Status::IoError("permission denied").WithContext("while opening /tmp/db");
  EXPECT_EQ(s.code(), StatusCode::kIoError);
  EXPECT_EQ(s.message(), "while opening /tmp/db: permission denied");
  EXPECT_TRUE(Status::Ok().WithContext("noise").ok());
}

// --- Result<T> ------------------------------------------------------------

TEST(Result, HoldsValue) {
  Result<int> r{42};
  ASSERT_TRUE(r.ok());
  EXPECT_EQ(r.value(), 42);
  EXPECT_EQ(*r, 42);
  EXPECT_TRUE(r.status().ok());
}

TEST(Result, HoldsError) {
  Result<int> r{Status::NotFound("nope")};
  ASSERT_FALSE(r.ok());
  EXPECT_EQ(r.status().code(), StatusCode::kNotFound);
  EXPECT_EQ(r.value_or(7), 7);
}

TEST(Result, ConstructedFromOkStatusBecomesInternalError) {
  // A Result built from an OK Status has no value, which would be a silent bug
  // at every call site. It must fail loudly instead.
  Result<int> r{Status::Ok()};
  EXPECT_FALSE(r.ok());
  EXPECT_EQ(r.status().code(), StatusCode::kInternalError);
}

TEST(Result, SupportsMoveOnlyTypes) {
  Result<std::unique_ptr<int>> r{std::make_unique<int>(5)};
  ASSERT_TRUE(r.ok());
  auto ptr = std::move(r).value();
  EXPECT_EQ(*ptr, 5);
}

TEST(Result, ArrowOperator) {
  Result<std::string> r{std::string{"hello"}};
  ASSERT_TRUE(r.ok());
  EXPECT_EQ(r->size(), 5u);
}

// --- propagation macros ---------------------------------------------------

Status FailsWith(StatusCode c) { return Status{c, "boom"}; }

Status PropagatesError() {
  SLATE_RETURN_IF_ERROR(Status::Ok());
  SLATE_RETURN_IF_ERROR(FailsWith(StatusCode::kDeadlock));
  return Status::Internal("should not be reached");
}

TEST(Macros, ReturnIfErrorShortCircuits) {
  const Status s = PropagatesError();
  EXPECT_EQ(s.code(), StatusCode::kDeadlock);
}

Result<int> Doubled(int x) {
  if (x < 0) return Status::InvalidArgument("negative");
  return x * 2;
}

Result<int> Quadrupled(int x) {
  SLATE_ASSIGN_OR_RETURN(auto once, Doubled(x));
  SLATE_ASSIGN_OR_RETURN(auto twice, Doubled(once));
  return twice;
}

TEST(Macros, AssignOrReturnBindsAndPropagates) {
  auto good = Quadrupled(3);
  ASSERT_TRUE(good.ok());
  EXPECT_EQ(good.value(), 12);

  auto bad = Quadrupled(-1);
  ASSERT_FALSE(bad.ok());
  EXPECT_EQ(bad.status().code(), StatusCode::kInvalidArgument);
}

TEST(Macros, AssignOrReturnNestsWithoutNameCollision) {
  // Two expansions in the same scope must not collide (__COUNTER__ based).
  auto f = []() -> Result<int> {
    SLATE_ASSIGN_OR_RETURN(auto a, Doubled(1));
    SLATE_ASSIGN_OR_RETURN(auto b, Doubled(2));
    SLATE_ASSIGN_OR_RETURN(auto c, Doubled(3));
    return a + b + c;
  };
  auto r = f();
  ASSERT_TRUE(r.ok());
  EXPECT_EQ(r.value(), 2 + 4 + 6);
}

TEST(Macros, CheckAbortsOnFailure) {
  EXPECT_DEATH(SLATE_CHECK(1 == 2, "arithmetic broke"), "arithmetic broke");
}

TEST(StatusCodeNames, EveryCodeHasAName) {
  for (uint16_t i = 0; i <= static_cast<uint16_t>(StatusCode::kInternalError); ++i) {
    const char* name = StatusCodeToString(static_cast<StatusCode>(i));
    EXPECT_STRNE(name, "Unknown") << "code " << i << " is missing from StatusCodeToString";
  }
}

}  // namespace
}  // namespace slate
