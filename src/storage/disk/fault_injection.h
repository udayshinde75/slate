// Test-only fault injection at the device boundary.
//
// The crash matrix in phase 7a killed the process between *operations*, and a
// mutation test proved that blind: breaking the dual-header alternation went
// undetected, because SIGKILL almost never lands inside one of a handful of
// short write-plus-fsync windows.
//
// Injecting here converts crash timing from a probability into an ENUMERATION.
// "Abort before physical write N", swept over every N, reaches every window
// including the one-write-wide ones that matter most.
//
// This is a seam, not a mock: the real FileHandle, the real syscalls and the
// real file are all still in play. Only the moment of death is chosen.
//
// Compiled to nothing unless SLATE_FAULT_INJECTION is defined, so release
// builds carry no branch.
#pragma once

#include <atomic>
#include <cstdint>

namespace slate::fault {

enum class FaultKind {
  kNone,
  kAbortBeforeWrite,  // die with the write never issued: the page is stale
  kAbortAfterWrite,   // die with the write issued but nothing after it
  kTearWrite,         // issue only the first half, then die: a torn page
};

struct Injector {
  std::atomic<uint64_t> writes_seen{0};
  uint64_t trigger_at = 0;  // 1-based index of the write to fault on; 0 = off
  FaultKind kind = FaultKind::kNone;
};

// Process-global by design: the injector must survive into a forked child,
// which is where the fault actually fires.
Injector* Current() noexcept;
void Install(Injector* injector) noexcept;

// Called by FileHandle::WriteAt. Returns the number of bytes to actually write
// (which may be truncated for a torn write), or terminates the process.
// `full_length` is returned unchanged when no fault is configured.
size_t OnWrite(size_t full_length) noexcept;

}  // namespace slate::fault
