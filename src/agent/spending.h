#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace next {

/// What some days cost, in tokens of new input by the price list: cache written 1.25, or 2 for one hour, cache read 0.05, output 5.
/// The models are not weighed. It is for comparing, and is not a bill.
struct SpendingDays {
    enum Output { Thinking, Commands, Files, Agents, OtherTools, Answers, BetweenSteps, OutputCount };

    double cost = 0;
    double written = 0;
    double read = 0;
    double output = 0;
    /// Of the agents, and not of the main conversations.
    double agents = 0;
    /// Written again because the cache had ended, and how often.
    double again = 0;
    int lost = 0;
    /// In requests with less than 100 thousand tokens of context, with less than 200 thousand, and with more.
    std::array<double, 3> bySize{};
    /// Tokens, not cost.
    std::array<double, OutputCount> outputs{};
    /// How the cost would change if the agents had a cache of one hour. Below 0 it saves.
    double hourCache = 0;
    int requests = 0;

    double Share(double part) const { return cost > 0 ? part / cost : 0; }
};

/// The 7 days until now, and the 7 days before them.
struct SpendingWeeks {
    SpendingDays now;
    SpendingDays before;
};

struct Spending {
    SpendingWeeks all;
    SpendingWeeks project;
    int files = 0;
};

/// How far the reading is, for the screen.
struct SpendingProgress {
    std::atomic<uint64_t> read = 0;
    std::atomic<uint64_t> all = 0;
};

/// Reads the files of Claude Code in these folders of accounts. Only sizes and names of tools are taken, no text. They can have many
/// GB, so it is for another thread, and each file is read from where the two weeks begin. `project` is the folder that is open, `now` in seconds.
Spending ReadSpending(const std::vector<std::filesystem::path>& accounts, const std::filesystem::path& project, int64_t now, SpendingProgress& progress);

} // namespace next
