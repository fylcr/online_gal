#include "scheduler_helpers.hpp"

namespace artemis::scheduler::parity {

bool finalizeFdAndScheduleTimeout(FdScheduleState& state, std::int64_t now,
                                  const std::function<void(void*)>& releaseChild) {
    if (state.childBuffer != nullptr) {
        if (releaseChild) releaseChild(state.childBuffer);
        state.childBuffer = nullptr;
    }
    bool scheduled = false;
    if (state.pendingFd != -1) {
        FdTreeEntry& entry = state.ordered[state.pendingFd];
        entry.fd = state.pendingFd;
        entry.deadline = now + state.timeoutDelta;
        if (state.count < static_cast<std::int32_t>(state.ordered.size())) {
            state.count = static_cast<std::int32_t>(state.ordered.size());
        }
        scheduled = true;
    }
    state.pendingFd = -1;
    state.tailFlag = 0;
    return scheduled;
}

std::size_t closeExpiredFds(FdScheduleState& state, std::int64_t now,
                            const std::function<void(std::int32_t)>& closeFd) {
    std::size_t closed = 0;
    for (auto it = state.ordered.begin(); it != state.ordered.end();) {
        if (it->second.deadline <= now) {
            const std::int32_t fd = it->first;
            it = state.ordered.erase(it);
            if (closeFd) closeFd(fd);
            ++closed;
        } else {
            ++it;
        }
    }
    if (closed != 0) {
        state.count = static_cast<std::int32_t>(state.ordered.size());
        if (state.count == 0) state.tailFlag = 0;
    }
    return closed;
}

void advanceCounterWithOptionalCallback(
    CounterObject& obj, const std::function<void(std::uint32_t)>& invokeByIndex) {
    if (obj.callbackFlag != 0 && obj.table != nullptr) {
        const std::uint32_t index = obj.table->slot8;
        if (index != 0 && invokeByIndex) invokeByIndex(index);
    }
    if (obj.counter != nullptr) {
        obj.counter->counter += 1;
    }
}

}  // namespace artemis::scheduler::parity
