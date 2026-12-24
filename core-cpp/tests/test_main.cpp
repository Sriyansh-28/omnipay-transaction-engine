#include <iostream>
#include <cassert>
#include <chrono>
#include <limits>
#include <thread>
#include <vector>
#include <string>

#include "omnipay/money.hpp"
#include "omnipay/types.hpp"
#include "omnipay/instrument/PaymentInstrumentFactory.hpp"
#include "omnipay/risk/VelocityCheckStrategy.hpp"
#include "omnipay/risk/GeoAnomalyStrategy.hpp"
#include "omnipay/risk/CompositeRiskStrategy.hpp"
#include "omnipay/observer/AuditLoggingObserver.hpp"
#include "omnipay/observer/LatencyTelemetryObserver.hpp"
#include "omnipay/observer/AlertDispatchObserver.hpp"
#include "omnipay/concurrency/ConcurrentQueue.hpp"
#include "omnipay/concurrency/TransactionProcessorPool.hpp"
#include "omnipay/engine/TransactionEngine.hpp"

using namespace omnipay;

#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[FAIL] Line " << __LINE__ << ": " << (msg) << std::endl; \
            std::exit(1); \
        } \
    } while (0)

static Money usd(const std::string& text) {
    return Money::parse(text);
}

template <typename F>
static bool throwsInvalidArgument(F action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

void testMoney() {
    std::cout << ">>> Running Unit Test: Money (rounding, parsing, limits)..." << std::endl;

    // Prices that lose a cent if the double is truncated instead of rounded
    TEST_ASSERT(Money::fromDouble(19.99).cents() == 1999, "19.99 must be 1999 cents");
    TEST_ASSERT(Money::fromDouble(0.29).cents() == 29, "0.29 must be 29 cents");
    TEST_ASSERT(Money::fromDouble(1.15).cents() == 115, "1.15 must be 115 cents");
    for (int64_t cents = 0; cents < 1000000; ++cents) {
        TEST_ASSERT(Money::fromDouble(static_cast<double>(cents) / 100.0).cents() == cents,
                    "Every price up to 9999.99 must survive the trip through a double");
    }

    // 0.125 and 0.375 are exact in binary, so these really are half cents
    TEST_ASSERT(Money::fromDouble(0.125).cents() == 13, "Half a cent must round up");
    TEST_ASSERT(Money::fromDouble(0.375).cents() == 38, "Half a cent must round up, also from an odd cent");
    TEST_ASSERT(Money::fromDouble(-0.125).cents() == -13, "Half a cent must round away from zero");
    TEST_ASSERT(Money::fromDouble(0.124).cents() == 12, "Less than half a cent must round down");

    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), 1e17, -1e17}) {
        TEST_ASSERT(throwsInvalidArgument([bad]() { Money::fromDouble(bad); }), "Must reject " + std::to_string(bad));
    }

    // Percentages: 1.5% of 1.00 is exactly 1.5 cents, 0.05% of 10.00 is exactly half a cent
    TEST_ASSERT(usd("1.00").basisPoints(150).cents() == 2, "1.5 cents must round to 2");
    TEST_ASSERT(usd("0.33").basisPoints(150).cents() == 0, "0.495 cents must round to 0");
    TEST_ASSERT(usd("0.34").basisPoints(150).cents() == 1, "0.51 cents must round to 1");
    TEST_ASSERT(usd("10.00").basisPoints(5).cents() == 1, "0.5 cents must round to 1");
    TEST_ASSERT(usd("9.99").basisPoints(5).cents() == 0, "0.4995 cents must round to 0");
    TEST_ASSERT(usd("-1.00").basisPoints(150).cents() == -2, "-1.5 cents must round to -2");
    TEST_ASSERT(usd("12345.67").basisPoints(10000) == usd("12345.67"), "100% must be the whole amount");
    TEST_ASSERT(Money::fromCents(INT64_MAX).basisPoints(10000).cents() == INT64_MAX, "100% must not overflow");

    // Text
    TEST_ASSERT(usd("49.99").cents() == 4999, "49.99");
    TEST_ASSERT(usd("0.1").cents() == 10, "One decimal means tens of cents");
    TEST_ASSERT(usd("5000").cents() == 500000, "No decimals means whole dollars");
    TEST_ASSERT(usd("-0.05").cents() == -5, "-0.05");
    for (const char* bad : {"", ".", "-", "abc", "1.234", "1.2.3", "1,000.00", "1e3", " 5", "5 ", "+5", "nan",
                            "99999999999999999999"}) {
        TEST_ASSERT(throwsInvalidArgument([bad]() { Money::parse(bad); }), "Must reject text: " + std::string(bad));
    }
    TEST_ASSERT(Money::fromCents(4999).toString() == "49.99", "49.99 as text");
    TEST_ASSERT(Money::fromCents(5).toString() == "0.05", "0.05 as text");
    TEST_ASSERT(Money::fromCents(-5).toString() == "-0.05", "-0.05 as text");
    TEST_ASSERT(Money::fromCents(INT64_MIN).toString() == "-92233720368547758.08", "Smallest amount as text");

    // A sum that does not fit must stay huge, not wrap round to a negative amount
    TEST_ASSERT(Money::fromCents(INT64_MAX) + usd("0.01") == Money::fromCents(INT64_MAX), "Sum must stop at the top");
    TEST_ASSERT(Money::fromCents(INT64_MIN) - usd("0.01") == Money::fromCents(INT64_MIN), "Sum must stop at the bottom");
    TEST_ASSERT(Money::fromCents(INT64_MIN) + usd("-0.01") == Money::fromCents(INT64_MIN), "Sum must stop at the bottom");
    TEST_ASSERT(Money::fromCents(INT64_MAX) - usd("-0.01") == Money::fromCents(INT64_MAX), "Sum must stop at the top");

    std::cout << "[PASS] Money verified." << std::endl;
}

void testMoneyInPayments() {
    std::cout << ">>> Running Unit Test: Whole cents in balances, limits and fees..." << std::endl;
    const RiskEvaluation lowRisk;

    // Three payments that use up the balance exactly. With double, the last one was refused.
    DebitCardPayment debit("4111111111111111", "John Smith", 8, 2029, "PIN_TOKEN_999",
                           DebitAccountType::CHECKING, usd("20.00"), usd("500.00"));
    for (const char* amount : {"7.30", "7.41", "5.29"}) {
        TEST_ASSERT(debit.authorize(usd(amount), "USD", lowRisk).success, "Must approve " + std::string(amount));
    }
    TEST_ASSERT(debit.getAvailableBalance() == Money(), "Balance must be exactly zero");
    TEST_ASSERT(debit.authorize(usd("0.01"), "USD", lowRisk).responseCode == "51", "One more cent must be refused");

    // Exactly the ten-minute limit is allowed, one cent more is not
    VelocityCheckStrategy velocity;
    TransactionContext ctx;
    ctx.accountId = "ACC-VOLUME";
    RiskEvaluation eval;
    for (const char* amount : {"957.47", "1181.71", "860.82"}) { // 3000.00
        ctx.amount = usd(amount);
        ctx.timestamp += std::chrono::seconds(100);
        eval = velocity.evaluate(ctx);
    }
    TEST_ASSERT(eval.ruleTriggers.empty(), "Exactly 3000.00 must not be over the 3000.00 limit");
    ctx.amount = usd("0.01");
    ctx.timestamp += std::chrono::seconds(100);
    eval = velocity.evaluate(ctx);
    TEST_ASSERT(eval.ruleTriggers.size() == 1, "3000.01 must be over the limit");
    TEST_ASSERT(eval.evaluationNotes.find("($3000.01)") != std::string::npos, "Notes must show the exact volume");

    // Two amounts whose sum does not fit in 64 bits must still count as over the limit
    ctx.accountId = "ACC-HUGE";
    ctx.amount = Money::fromCents(INT64_MAX);
    velocity.evaluate(ctx);
    TEST_ASSERT(velocity.evaluate(ctx).ruleTriggers.size() == 1, "A huge volume must be over the limit");

    // Fees: a percentage rounded to the cent, plus a fixed part
    CreditCardPayment credit("4111111111111111", "Jane Doe", 11, 2028, "456");
    NFCTokenPayment nfc("4888888888888888", "40010075050", "DUMMY_ARQC_CRYPTOGRAM", 10);
    QRWalletPayment qr("00020101021226480014com.omnipay.qr", "USER_WALLET_77");
    DebitCardPayment debitForFee("4111111111111111", "John Smith", 8, 2029, "PIN_TOKEN_999");
    TEST_ASSERT(credit.authorize(usd("1.00"), "USD", lowRisk).fee == usd("0.12"), "Credit: 1.5 cents + 0.10");
    TEST_ASSERT(debitForFee.authorize(usd("10.00"), "USD", lowRisk).fee == usd("0.22"), "Debit: 0.5 cents + 0.21");
    TEST_ASSERT(nfc.authorize(usd("1.25"), "USD", lowRisk).fee == usd("0.10"), "NFC: 1.5 cents + 0.08");
    TEST_ASSERT(qr.authorize(usd("0.62"), "USD", lowRisk).fee == usd("0.05"), "QR: 0.496 cents + 0.05");
    TEST_ASSERT(qr.authorize(usd("0.63"), "USD", lowRisk).fee == usd("0.06"), "QR: 0.504 cents + 0.05");

    // The factory reads amounts as text
    const auto fromText = [](const std::string& balance) {
        return PaymentInstrumentFactory::createFromParameters(
            InstrumentType::DEBIT_CARD, {{"cardNumber", "4111111111111111"}, {"availableBalance", balance}});
    };
    const auto created = fromText("49.9");
    TEST_ASSERT(static_cast<DebitCardPayment&>(*created).getAvailableBalance() == usd("49.90"), "49.9 is 49.90");
    TEST_ASSERT(static_cast<DebitCardPayment&>(*created).getDailyLimit() == usd("2500.00"), "Default daily limit");
    TEST_ASSERT(throwsInvalidArgument([&fromText]() { fromText("49.999"); }), "A fraction of a cent must be rejected");

    std::cout << "[PASS] Whole cents verified." << std::endl;
}

void testPaymentInstrumentsAndFactory() {
    std::cout << ">>> Running Unit Test: Factory Pattern & Polymorphic Instruments..." << std::endl;

    // 1. Valid Credit Card (Visa)
    auto visa = PaymentInstrumentFactory::createCreditCard(
        "4111111111111111", "Jane Doe", 11, 2028, "456", "94105", true);
    TEST_ASSERT(visa->validate() == true, "Visa card should be valid");
    TEST_ASSERT(visa->getType() == InstrumentType::CREDIT_CARD, "Type should be CREDIT_CARD");
    TEST_ASSERT(visa->getBrand() == "VISA", "Brand should be VISA");
    TEST_ASSERT(visa->getMaskedIdentifier().find("411111") == 0, "Masked PAN must start with BIN 411111");

    // 2. Invalid Credit Card (Bad Luhn)
    auto badCard = PaymentInstrumentFactory::createCreditCard(
        "4111111111111112", "Jane Doe", 11, 2028, "456");
    TEST_ASSERT(badCard->validate() == false, "Invalid Luhn card should fail validation");

    // 3. Debit Card with Balance & Limit checks
    auto debit = PaymentInstrumentFactory::createDebitCard(
        "4111111111111111", "John Smith", 8, 2029, "PIN_TOKEN_999",
        DebitAccountType::CHECKING, usd("1000.00"), usd("500.00"));
    TEST_ASSERT(debit->validate() == true, "Debit card should validate");
    RiskEvaluation lowRisk{5.0, RiskAction::APPROVE, {}, "Normal", 10};
    
    // Auth within limits
    auto debitAuth1 = debit->authorize(usd("200.00"), "USD", lowRisk);
    TEST_ASSERT(debitAuth1.success == true, "Debit authorization should succeed under limit");

    // Auth exceeding daily limit ($500 limit, requesting $600)
    auto debitAuth2 = debit->authorize(usd("600.00"), "USD", lowRisk);
    TEST_ASSERT(debitAuth2.success == false, "Debit authorization should fail when exceeding limit");
    TEST_ASSERT(debitAuth2.responseCode == "61", "Exceeds daily limit response code expected");

    // 4. NFC Token (Apple Pay)
    auto nfc = PaymentInstrumentFactory::createNFCToken(
        "4888888888888888", "40010075050", "DUMMY_ARQC_CRYPTOGRAM", 10,
        NFCPayProvider::APPLE_PAY, true, 60);
    TEST_ASSERT(nfc->validate() == true, "NFC Token should validate");
    TEST_ASSERT(nfc->getBrand() == "APPLE_PAY", "NFC Provider should match Apple Pay");
    auto nfcAuth = nfc->authorize(usd("50.00"), "USD", lowRisk);
    TEST_ASSERT(nfcAuth.success == true, "NFC auth should succeed");

    // 5. QR Wallet (EMVCo Dynamic)
    auto qr = PaymentInstrumentFactory::createQRWallet(
        "00020101021226480014com.omnipay.qr0110TESTMERCH520459995303840540510.005802US5910TEST STORE6007SF6304ABCD",
        "USER_WALLET_77", QRWalletProvider::ALIPAY, true, 300, "SIG_VALID");
    TEST_ASSERT(qr->validate() == true, "QR Wallet should validate");
    TEST_ASSERT(qr->getBrand() == "ALIPAY", "QR Wallet brand should be ALIPAY");
    auto qrAuth = qr->authorize(usd("15.00"), "USD", lowRisk);
    TEST_ASSERT(qrAuth.success == true, "QR authorization should succeed");

    std::cout << "[PASS] Payment Instruments & Factory Pattern verified." << std::endl;
}

void testRiskScoringStrategies() {
    std::cout << ">>> Running Unit Test: Strategy Pattern (Velocity, GeoAnomaly, Composite)..." << std::endl;

    // 1. Velocity Strategy
    VelocityCheckStrategy velocity;
    TransactionContext ctxBase;
    ctxBase.transactionId = "TX-VEL-1";
    ctxBase.accountId = "ACC-VEL-100";
    ctxBase.amount = usd("100.00");
    ctxBase.timestamp = std::chrono::system_clock::now();

    // Submit 4 transactions in quick succession (should be allowed / challenge)
    for (int i = 0; i < 4; ++i) {
        ctxBase.transactionId = "TX-VEL-" + std::to_string(i);
        auto eval = velocity.evaluate(ctxBase);
        TEST_ASSERT(eval.action != RiskAction::DECLINE_FRAUD, "Under-limit transactions should not be declined for fraud");
    }

    // 5th transaction triggers velocity burst breach (> 5 in 60s)
    ctxBase.transactionId = "TX-VEL-5";
    auto burstEval = velocity.evaluate(ctxBase);
    TEST_ASSERT(burstEval.action == RiskAction::DECLINE_FRAUD, "Burst frequency breach should trigger DECLINE_FRAUD");
    TEST_ASSERT(burstEval.score >= 80.0, "Velocity score should be elevated");

    // 2. GeoAnomaly Strategy (Impossible Travel)
    GeoAnomalyStrategy geo;
    TransactionContext geoCtx1;
    geoCtx1.transactionId = "TX-GEO-1";
    geoCtx1.accountId = "ACC-TRAVELER-1";
    geoCtx1.location = {37.7749, -122.4194, "US", "San Francisco"}; // SF
    geoCtx1.timestamp = std::chrono::system_clock::now();
    auto geoEval1 = geo.evaluate(geoCtx1);
    TEST_ASSERT(geoEval1.action == RiskAction::APPROVE, "Initial transaction in US should be approved");

    // Second transaction 5 minutes later in London (~8,600 km away!)
    TransactionContext geoCtx2;
    geoCtx2.transactionId = "TX-GEO-2";
    geoCtx2.accountId = "ACC-TRAVELER-1";
    geoCtx2.location = {51.5074, -0.1278, "GB", "London"}; // London
    geoCtx2.timestamp = geoCtx1.timestamp + std::chrono::minutes(5); // 5 min later
    auto geoEval2 = geo.evaluate(geoCtx2);
    TEST_ASSERT(geoEval2.action == RiskAction::DECLINE_FRAUD, "Impossible travel speed (>800 km/h) must be DECLINE_FRAUD");
    TEST_ASSERT(geoEval2.score >= 90.0, "Impossible travel risk score should be >= 90.0");

    // 3. Composite Risk Strategy
    auto composite = std::make_shared<CompositeRiskStrategy>();
    composite->addStrategy(std::make_shared<VelocityCheckStrategy>(), 0.5, true);
    composite->addStrategy(std::make_shared<GeoAnomalyStrategy>(), 0.5, true);

    TransactionContext normalCtx;
    normalCtx.transactionId = "TX-NORM-1";
    normalCtx.accountId = "ACC-NORMAL-99";
    normalCtx.amount = usd("25.00");
    normalCtx.location = {37.7749, -122.4194, "US", "San Francisco"};
    normalCtx.timestamp = std::chrono::system_clock::now();

    auto compEval = composite->evaluate(normalCtx);
    TEST_ASSERT(compEval.action == RiskAction::APPROVE, "Normal baseline transaction must be approved");
    TEST_ASSERT(compEval.score < 30.0, "Score should be well below approval threshold");

    std::cout << "[PASS] Strategy Pattern & Risk Engines verified." << std::endl;
}

void testDebitCardCannotBeOverspent() {
    std::cout << ">>> Running Unit Test: Many payments from one debit card at once..." << std::endl;

    // Money for 20,000 payments, but twice as many are sent, spread over four workers
    TransactionEngineConfig config;
    config.workerThreads = 4;
    config.enableDefaultObservers = false;
    config.enableDefaultRiskPipeline = false; // It would stop this many payments from one account
    TransactionEngine engine(config);
    const auto card = std::make_shared<DebitCardPayment>("4111111111111111", "John Smith", 8, 2029, "PIN_TOKEN_999",
                                                         DebitAccountType::CHECKING, usd("200.00"), usd("500.00"));
    TransactionContext ctx;
    ctx.amount = usd("0.01");
    const std::vector<std::pair<TransactionContext, std::shared_ptr<IPaymentInstrument>>> batch(40000, {ctx, card});

    int approved = 0;
    for (const auto& result : engine.processBatch(batch)) {
        if (result.status == TransactionStatus::AUTHORIZED) ++approved;
    }
    TEST_ASSERT(approved == 20000, "Must approve 20000 payments, not " + std::to_string(approved));
    TEST_ASSERT(card->getAvailableBalance() == Money(), "The balance must be used up exactly");

    std::cout << "[PASS] Debit card balance under load verified." << std::endl;
}

void testObserverPattern() {
    std::cout << ">>> Running Unit Test: Observer Pattern (Audit, Latency, Alert Dispatch)..." << std::endl;

    auto audit = std::make_shared<AuditLoggingObserver>();
    auto telemetry = std::make_shared<LatencyTelemetryObserver>();
    auto alert = std::make_shared<AlertDispatchObserver>(70.0);

    bool alertFired = false;
    alert->setAlertCallback([&alertFired](const AlertEvent& ev) {
        alertFired = true;
        TEST_ASSERT(ev.riskScore >= 70.0, "Alert callback must have elevated risk score");
    });

    TransactionEngine::EngineConfig cfg;
    cfg.workerThreads = 2;
    cfg.enableDefaultObservers = false; // Custom observer registration
    TransactionEngine engine(cfg);

    engine.registerObserver(audit);
    engine.registerObserver(telemetry);
    engine.registerObserver(alert);

    auto card = PaymentInstrumentFactory::createCreditCard(
        "4111111111111111", "Audit Tester", 12, 2028, "123", "94105", true);

    TransactionContext ctx;
    ctx.transactionId = "TX-OBS-101";
    ctx.accountId = "ACC-OBS-USER";
    ctx.amount = usd("75.00");
    ctx.location = {37.7749, -122.4194, "US", "SF"};
    ctx.timestamp = std::chrono::system_clock::now();

    auto res = engine.processTransaction(ctx, *card);
    TEST_ASSERT(res.status == TransactionStatus::AUTHORIZED, "Transaction should be authorized");

    TEST_ASSERT(audit->getEntryCount() >= 3, "Audit trail should have logged ingest, risk, and completion");
    auto stats = telemetry->getSnapshot();
    TEST_ASSERT(stats.totalTransactions == 1, "Telemetry total transactions count must be 1");
    TEST_ASSERT(stats.successfulTransactions == 1, "Telemetry success count must be 1");
    TEST_ASSERT(stats.averageLatencyMs > 0.0, "Average latency should be positive");

    std::cout << "[PASS] Observer Pattern verified." << std::endl;
}

void testLatencyPercentilesFollowRecentTraffic() {
    std::cout << ">>> Running Unit Test: Latency percentiles after the sample buffer is full..." << std::endl;

    LatencyTelemetryObserver telemetry(100);
    const TransactionContext ctx;
    TransactionResult result;
    const auto record = [&](uint64_t micros, int times) {
        result.latencyMicros = micros;
        for (int i = 0; i < times; ++i) telemetry.onTransactionCompleted(ctx, result);
    };

    record(1000, 100); // fills the buffer
    record(9000, 60);  // replaces the 60 oldest samples
    auto stats = telemetry.getSnapshot();
    TEST_ASSERT(stats.p50LatencyMs == 9.0, "p50 must follow the recent, slower payments");
    TEST_ASSERT(stats.minLatencyMs == 1.0, "The 40 newest of the fast samples must still be there");

    record(9000, 40);  // now every fast sample has been replaced
    TEST_ASSERT(telemetry.getSnapshot().minLatencyMs == 9.0, "Old samples must be gone");

    telemetry.reset();
    record(2000, 1);
    TEST_ASSERT(telemetry.getSnapshot().maxLatencyMs == 2.0, "reset() must forget old samples");

    std::cout << "[PASS] Latency percentiles verified." << std::endl;
}

void testConcurrencyAndProcessorPool() {
    std::cout << ">>> Running Unit Test: Multithreading & Concurrent Processor Pool..." << std::endl;

    TransactionProcessorPool pool(4, 5000);
    std::atomic<int> counter{0};
    constexpr int totalTasks = 1000;

    std::vector<std::future<int>> futures;
    futures.reserve(totalTasks);

    for (int i = 0; i < totalTasks; ++i) {
        futures.push_back(pool.submit([&counter, i]() {
            counter.fetch_add(1, std::memory_order_relaxed);
            return i * 2;
        }));
    }

    for (int i = 0; i < totalTasks; ++i) {
        int res = futures[i].get();
        TEST_ASSERT(res == i * 2, "Future result must match returned computation");
    }

    TEST_ASSERT(counter.load() == totalTasks, "Atomic counter must reflect all executed tasks");
    pool.shutdown();
    TEST_ASSERT(pool.isRunning() == false, "Pool should report stopped after shutdown");

    std::cout << "[PASS] Concurrency & Thread Pool verified." << std::endl;
}

int main() {
    std::cout << "============================================================" << std::endl;
    std::cout << "OmniPay C++17 Core Engine: Comprehensive Unit Test Suite" << std::endl;
    std::cout << "============================================================" << std::endl;

    testMoney();
    testMoneyInPayments();
    testPaymentInstrumentsAndFactory();
    testRiskScoringStrategies();
    testDebitCardCannotBeOverspent();
    testObserverPattern();
    testLatencyPercentilesFollowRecentTraffic();
    testConcurrencyAndProcessorPool();

    std::cout << "\n============================================================" << std::endl;
    std::cout << "ALL OMNIPAY UNIT TESTS PASSED WITH 100% SUCCESS!" << std::endl;
    std::cout << "============================================================" << std::endl;
    return 0;
}
