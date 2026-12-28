// Independent C++17 helpers covering original scheduler-module gaps.
//
// Models the two backlog functions by their observable field/loop semantics:
//   id 1131: fd timeout scheduling (ordered tree insert/update, expired close)
//   id 2020: optional callback before incrementing the counter at +0xc
// Standalone; not wired into host/runtime.cpp, no runtime verification done.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <vector>

namespace artemis::scheduler::parity {

// --- id 1131: finalize fd and schedule timeout -----------------------------
// Original field layout (wasm object base):
//   +0x30 timeout delta, +0x34 tree root, +0x38 tree end, +0x3c count,
//   +0x34/+0x28/+0x30/+0x34 tree links, +0x34 fd slot, +0x3c cleared.
struct FdTreeEntry {
    std::int32_t fd = -1;         // node +0x10 key
    std::int64_t deadline = 0;    // node +0x14 / +0x20 deadline stamp
};

struct FdScheduleState {
    void* childBuffer = nullptr;       // +0x30 (freed and nulled on finalize)
    std::int32_t pendingFd = -1;       // +0x34
    std::int64_t timeoutDelta = 0;     // +0x20
    std::int32_t count = 0;            // +0x2c
    std::int32_t tailFlag = 0;         // +0x3c
    std::map<std::int32_t, FdTreeEntry> ordered;  // ordered tree keyed by fd
};

struct ExpiredFd {
    std::int32_t fd = -1;
    std::int64_t deadline = 0;
};

// Clears the pending child buffer (calls destructor hooks), inserts or updates
// the pending fd with deadline = now + timeoutDelta, clears pendingFd/tailFlag.
// Returns true when a pending fd != -1 was scheduled.
bool finalizeFdAndScheduleTimeout(FdScheduleState& state, std::int64_t now,
                                  const std::function<void(void*)>& releaseChild);

// Collects entries whose deadline is at or before now (ordered by fd), removes
// them and forwards each to closeFd. Returns number closed.
std::size_t closeExpiredFds(FdScheduleState& state, std::int64_t now,
                            const std::function<void(std::int32_t)>& closeFd);

// --- id 2020: advance counter after optional callback ----------------------
struct CounterState {
    std::uint32_t counter = 0;  // struct +0x0c
};

struct CallbackTable {
    std::uint32_t slot8 = 0;  // +0x08 function-table index
};

struct CounterObject {
    CounterState* counter = nullptr;    // object +0x1bc
    std::uint32_t callbackFlag = 0;     // object +0x54
    CallbackTable* table = nullptr;     // object +0x1e4
};

// Mirrors: if object->flag(+0x54) != 0 { idx = table(+0x1e4)->slot8;
// if (idx != 0) invoke callback(obj); } counter->counter(+0x0c) += 1.
void advanceCounterWithOptionalCallback(
    CounterObject& obj, const std::function<void(std::uint32_t)>& invokeByIndex);

}  // namespace artemis::scheduler::parity
