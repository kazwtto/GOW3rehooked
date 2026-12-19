// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <mutex>

namespace Input {
// ReadStates(1) keeps the queued history. Run side effects once per player
// report and retain the masks for all 64 reports a queued read can replay.
class ModButtons {
public:
    template<class Filter>
    std::uint32_t Apply(std::uint64_t report, std::uint32_t buttons, bool interrupted, Filter filter) {
        std::scoped_lock lock(mutex);
        auto& entry = history[report % history.size()];
        if (report < latest || (report == latest && (!interrupted || captured))) {
            const auto mask = entry.report == report ? entry.consumed : history[latest % history.size()].consumed;
            return buttons & ~mask;
        }
        const auto previous = report == latest ? entry.consumed : 0;
        latest = report;
        captured = interrupted;
        const auto result = filter(buttons, interrupted);
        entry = {report, previous | (buttons & ~result)};
        return result & ~previous;
    }

private:
    struct Mask {
        std::uint64_t report{};
        std::uint32_t consumed{};
    };
    std::mutex mutex;
    std::array<Mask, 64> history{};
    std::uint64_t latest{};
    bool captured{};
};
} // namespace Input
