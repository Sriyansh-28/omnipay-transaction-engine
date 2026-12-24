#pragma once

#include <cstdint>
#include <string>

namespace omnipay {

/**
 * @brief An amount of money, stored as a whole number of cents.
 *
 * Whole cents add up exactly. A double cannot hold most prices exactly, and the small errors
 * add up: 20.00 - 7.30 - 7.41 gives 5.289999999999999, which is too little to pay 5.29.
 *
 * A plain number never turns into Money by itself. The caller has to say whether it holds cents,
 * text or a double, so 200 cannot mean 200 dollars in one place and 2 dollars in another.
 */
class Money {
public:
    constexpr Money() = default;

    static constexpr Money fromCents(int64_t cents) { return Money(cents); }

    /// Rounds to the nearest cent. Half a cent rounds away from zero.
    /// Throws std::invalid_argument if the amount is not a number or does not fit.
    static Money fromDouble(double amount);

    /// Reads text such as "49.99" or "5000" without going through a double.
    /// Throws std::invalid_argument for anything else, including a third decimal.
    static Money parse(const std::string& text);

    constexpr int64_t cents() const { return cents_; }

    /// For example "49.99".
    std::string toString() const;

    /// A percentage of this amount, for fees. One basis point is 0.01%, so 1.5% is 150.
    /// Rounds to the nearest cent. Half a cent rounds away from zero.
    constexpr Money basisPoints(int64_t rate) const {
        // Whole multiples of 10,000 need no rounding. Taking them out first also
        // keeps the multiplication from overflowing for any rate up to 100%.
        const int64_t exact = cents_ / 10000 * rate;
        const int64_t rest = cents_ % 10000 * rate;
        return Money(exact + (rest + (rest < 0 ? -5000 : 5000)) / 10000);
    }

    // Sums stop at the largest value instead of wrapping round to a negative one, so that
    // a huge amount still counts as over the limit in a risk rule.
    constexpr Money& operator+=(Money other) {
        if (other.cents_ > 0 && cents_ > INT64_MAX - other.cents_) {
            cents_ = INT64_MAX;
        } else if (other.cents_ < 0 && cents_ < INT64_MIN - other.cents_) {
            cents_ = INT64_MIN;
        } else {
            cents_ += other.cents_;
        }
        return *this;
    }

    constexpr Money& operator-=(Money other) {
        if (other.cents_ < 0 && cents_ > INT64_MAX + other.cents_) {
            cents_ = INT64_MAX;
        } else if (other.cents_ > 0 && cents_ < INT64_MIN + other.cents_) {
            cents_ = INT64_MIN;
        } else {
            cents_ -= other.cents_;
        }
        return *this;
    }

    friend constexpr Money operator+(Money a, Money b) { return a += b; }
    friend constexpr Money operator-(Money a, Money b) { return a -= b; }

    friend constexpr bool operator==(Money a, Money b) { return a.cents_ == b.cents_; }
    friend constexpr bool operator!=(Money a, Money b) { return a.cents_ != b.cents_; }
    friend constexpr bool operator<(Money a, Money b) { return a.cents_ < b.cents_; }
    friend constexpr bool operator>(Money a, Money b) { return a.cents_ > b.cents_; }
    friend constexpr bool operator<=(Money a, Money b) { return a.cents_ <= b.cents_; }
    friend constexpr bool operator>=(Money a, Money b) { return a.cents_ >= b.cents_; }

private:
    explicit constexpr Money(int64_t cents) : cents_(cents) {}

    int64_t cents_{0};
};

} // namespace omnipay
