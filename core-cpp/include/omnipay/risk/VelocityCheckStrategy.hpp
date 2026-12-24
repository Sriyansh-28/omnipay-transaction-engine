#pragma once

#include "omnipay/risk/IRiskScoringStrategy.hpp"
#include <mutex>
#include <unordered_map>
#include <deque>

namespace omnipay {

// Defined outside the class because g++ and clang reject a nested struct with default
// member values when it is also used as a default argument inside that class.
struct VelocityWindowConfig {
    uint32_t maxTransactionsPerMinute{5};
    Money maxVolumePerTenMinutes{Money::fromCents(300000)};
    uint32_t shortBurstWindowSeconds{60};
    uint32_t longWindowSeconds{600};
};

/**
 * @brief Real-time Velocity Check Strategy
 * Detects rapid burst transactions and anomalous card-testing patterns using sliding windows.
 */
class VelocityCheckStrategy : public IRiskScoringStrategy {
public:
    using WindowConfig = VelocityWindowConfig;

    explicit VelocityCheckStrategy(WindowConfig config = WindowConfig{});

    RiskEvaluation evaluate(const TransactionContext& ctx) override;
    std::string getStrategyName() const override { return "VelocityCheckStrategy"; }

    void resetHistory();

private:
    struct TxRecord {
        std::chrono::system_clock::time_point timestamp;
        Money amount;
    };

    WindowConfig config_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::deque<TxRecord>> accountHistory_;
};

} // namespace omnipay
