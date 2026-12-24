#include "omnipay/money.hpp"

#include <charconv>
#include <cmath>
#include <stdexcept>
#include <system_error>

namespace omnipay {

Money Money::fromDouble(double amount) {
    // Rounding matters here: 19.99 * 100 is 1998.9999999999998, which would truncate to 19.98.
    const double cents = std::round(amount * 100.0);

    // The first double too large for int64_t is 2^63. Written this way round, NaN fails too.
    constexpr double tooLarge = 9223372036854775808.0;
    if (!(std::abs(cents) < tooLarge)) {
        throw std::invalid_argument("Amount is not a number or is too large");
    }
    return Money(static_cast<int64_t>(cents));
}

Money Money::parse(const std::string& text) {
    // Drop the decimal point and pad to two decimals, so "49.9" becomes "4990" cents.
    std::string digits = text;
    size_t decimals = 0;
    const size_t point = digits.find('.');
    if (point != std::string::npos) {
        decimals = digits.size() - point - 1;
        digits.erase(point, 1);
    }

    const bool hasDigit = digits.find_first_of("0123456789") != std::string::npos;
    if (hasDigit && decimals <= 2) {
        digits.append(2 - decimals, '0');
        int64_t cents = 0;
        const char* end = digits.data() + digits.size();
        const auto result = std::from_chars(digits.data(), end, cents);
        if (result.ec == std::errc() && result.ptr == end) {
            return Money(cents);
        }
    }
    throw std::invalid_argument("Not a valid amount of money: \"" + text + "\"");
}

std::string Money::toString() const {
    // Unsigned, because the most negative int64_t has no positive counterpart.
    const bool negative = cents_ < 0;
    const uint64_t size = negative ? 0 - static_cast<uint64_t>(cents_) : static_cast<uint64_t>(cents_);

    std::string text = negative ? "-" : "";
    text += std::to_string(size / 100);
    text += size % 100 < 10 ? ".0" : ".";
    text += std::to_string(size % 100);
    return text;
}

} // namespace omnipay
