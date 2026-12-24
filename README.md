# OmniPay Transaction Engine & Mobile SDK

[![CI](https://github.com/Sriyansh-28/omnipay-transaction-engine/actions/workflows/ci.yml/badge.svg)](https://github.com/Sriyansh-28/omnipay-transaction-engine/actions/workflows/ci.yml)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-blue.svg)](https://en.cppreference.com/w/cpp/17)

A payment engine written in C++17. It checks a payment, scores its fraud risk, approves or declines it and writes an audit log, using a pool of worker threads.

This is a learning project, not a payment system:

- **Approvals are simulated.** No bank or card network is involved. A 3DS challenge always succeeds for an enrolled card, and a payment marked for manual review is approved like any other.
- **Everything stays in memory.** Nothing is saved. When the program stops, every balance and log entry is gone.
- **The Android and iOS code is untested.** Nothing in this repository builds it. See [Mobile SDK Code](#mobile-sdk-code-untested).

---

## Table of Contents
1. [Architecture Overview](#architecture-overview)
2. [UML Class & Architecture Diagrams](#uml-class--architecture-diagrams)
3. [Object-Oriented Design (OOD) Principles](#object-oriented-design-ood-principles)
4. [Design Patterns](#design-patterns)
5. [Concurrency](#concurrency)
6. [Money](#money)
7. [Mobile SDK Code (Untested)](#mobile-sdk-code-untested)
8. [Benchmark Results](#benchmark-results)
9. [Build and Test](#build-and-test)
10. [Project Structure](#project-structure)

---

## Architecture Overview

```
+-----------------------------------------------------------------------------------+
|                  Mobile client code (untested, nothing here builds it)            |
|  +---------------------------------------+  +-----------------------------------+ |
|  |       Android SDK (Java / JNI)        |  |     iOS SDK (Obj-C / Obj-C++)     | |
|  | - OmniPayClient                       |  | - OmniPayManager                  | |
|  | - OmniPayCheckoutActivity             |  | - OmniPayCheckoutViewController   | |
|  | - omnipay_jni.cpp                     |  | - OmniPayBridge.mm                | |
|  +---------------------------------------+  +-----------------------------------+ |
+------------------------------------------+----------------------------------------+
                                           |
+------------------------------------------v----------------------------------------+
|                            OmniPay core engine (C++17)                            |
|                                                                                   |
|  +---------------------+  +--------------------------+  +-----------------------+ |
|  |   Factory pattern   |  |     Strategy pattern     |  |    Observer pattern   | |
|  | - CreditCardPayment |  | - VelocityCheck          |  | - AuditLogging        | |
|  | - DebitCardPayment  |  | - GeoAnomaly (Haversine) |  | - LatencyTelemetry    | |
|  | - NFCTokenPayment   |  | - CompositeRisk          |  | - AlertDispatch       | |
|  | - QRWalletPayment   |  |                          |  |                       | |
|  +---------------------+  +--------------------------+  +-----------------------+ |
|                                                                                   |
|  +------------------------------------------------------------------------------+ |
|  |                    TransactionProcessorPool (worker threads)                 | |
|  |  - Bounded ConcurrentQueue (std::mutex and std::condition_variable)          | |
|  |  - std::atomic counters, threads joined on shutdown                          | |
|  +------------------------------------------------------------------------------+ |
+-----------------------------------------------------------------------------------+
```

---

## UML Class & Architecture Diagrams

### 1. Payment Instruments & Factory Pattern (Creational)

```mermaid
classDiagram
    class IPaymentInstrument {
        <<abstract>>
        +getType() InstrumentType*
        +getMaskedIdentifier() string*
        +getBrand() string*
        +validate() bool*
        +authorize(amount, currency, risk) AuthorizationResult*
        +capture(authCode, amount) CaptureResult*
        +refund(txId, amount, reason) RefundResult*
        +clone() unique_ptr~IPaymentInstrument~*
        +luhnCheck(cardNumber) bool$
        +maskPan(pan) string$
    }

    class CreditCardPayment {
        -string cardNumber_
        -string cardholderName_
        -int expiryMonth_
        -int expiryYear_
        -string cvv_
        -string billingZip_
        -bool is3dsEnrolled_
        +validate() bool
        +authorize(...) AuthorizationResult
        +capture(...) CaptureResult
        +refund(...) RefundResult
    }

    class DebitCardPayment {
        -string cardNumber_
        -string cardholderName_
        -string pinBlockToken_
        -DebitAccountType accountType_
        -Money availableBalance_
        -Money dailyLimit_
        +validate() bool
        +authorize(...) AuthorizationResult
        +capture(...) CaptureResult
        +refund(...) RefundResult
    }

    class NFCTokenPayment {
        -string devicePAN_
        -string tokenRequesterId_
        -string dynamicCryptogram_
        -uint32_t transactionCounter_
        -NFCPayProvider provider_
        -bool biometricAuthenticated_
        -int tokenAssuranceLevel_
        +validate() bool
        +authorize(...) AuthorizationResult
    }

    class QRWalletPayment {
        -string qrPayload_
        -string walletUserId_
        -QRWalletProvider provider_
        -bool isDynamic_
        -uint64_t ttlSeconds_
        -string signature_
        +validate() bool
        +isExpired() bool
        +authorize(...) AuthorizationResult
    }

    class PaymentInstrumentFactory {
        <<utility>>
        +createCreditCard(...) unique_ptr~IPaymentInstrument~$
        +createDebitCard(...) unique_ptr~IPaymentInstrument~$
        +createNFCToken(...) unique_ptr~IPaymentInstrument~$
        +createQRWallet(...) unique_ptr~IPaymentInstrument~$
        +createFromParameters(...) unique_ptr~IPaymentInstrument~$
    }

    IPaymentInstrument <|-- CreditCardPayment
    IPaymentInstrument <|-- DebitCardPayment
    IPaymentInstrument <|-- NFCTokenPayment
    IPaymentInstrument <|-- QRWalletPayment
    PaymentInstrumentFactory ..> IPaymentInstrument : Creates
```

### 2. Risk Scoring Strategy Pattern (Behavioral & Composite)

```mermaid
classDiagram
    class IRiskScoringStrategy {
        <<interface>>
        +evaluate(ctx) RiskEvaluation*
        +getStrategyName() string*
    }

    class VelocityCheckStrategy {
        -VelocityWindowConfig config_
        -mutex mutex_
        -unordered_map accountHistory_
        +evaluate(ctx) RiskEvaluation
        +resetHistory() void
    }

    class GeoAnomalyStrategy {
        -GeoAnomalyConfig config_
        -mutex mutex_
        -unordered_map lastSeenLocation_
        +calculateHaversineDistanceKm(lat1, lon1, lat2, lon2)$ double
        +evaluate(ctx) RiskEvaluation
        +resetHistory() void
    }

    class CompositeRiskStrategy {
        -vector~StrategyEntry~ strategies_
        -RiskThresholds thresholds_
        -mutex mutex_
        +addStrategy(strategy, weight, fastFail) void
        +evaluate(ctx) RiskEvaluation
    }

    IRiskScoringStrategy <|-- VelocityCheckStrategy
    IRiskScoringStrategy <|-- GeoAnomalyStrategy
    IRiskScoringStrategy <|-- CompositeRiskStrategy
    CompositeRiskStrategy o-- IRiskScoringStrategy : Aggregates
```

### 3. Event-Driven Observer Pattern & Engine Concurrency

```mermaid
classDiagram
    class ITransactionObserver {
        <<interface>>
        +onTransactionSubmitted(ctx)*
        +onRiskEvaluated(ctx, risk)*
        +onTransactionCompleted(ctx, result)*
        +onTransactionFailed(ctx, errCode, msg)*
    }

    class AuditLoggingObserver {
        -deque~AuditLogEntry~ logs_
        -mutex mutex_
        +getAuditTrail(maxCount) vector~AuditLogEntry~
    }

    class LatencyTelemetryObserver {
        -atomic~uint64_t~ totalCount_
        -atomic~uint64_t~ successCount_
        -vector~uint64_t~ latencySamplesMicros_
        +getSnapshot() LatencyStats
    }

    class AlertDispatchObserver {
        -double alertRiskThreshold_
        -AlertCallback alertCallback_
        +getDispatchedAlerts() vector~AlertEvent~
    }

    class ConcurrentQueue~T~ {
        -queue~T~ queue_
        -mutex mutex_
        -condition_variable cvNotEmpty_
        -condition_variable cvNotFull_
        +push(item) bool
        +pop(outItem) bool
        +shutdown() void
    }

    class TransactionProcessorPool {
        -vector~thread~ threads_
        -ConcurrentQueue~Task~ queue_
        -atomic~bool~ running_
        +submit(callable, args) future
        +shutdown() void
    }

    class TransactionEngine {
        -unique_ptr~TransactionProcessorPool~ pool_
        -shared_ptr~IRiskScoringStrategy~ riskStrategy_
        -vector~shared_ptr~ITransactionObserver~~ observers_
        +processTransaction(ctx, instrument) TransactionResult
        +processTransactionAsync(ctx, instrument) future
        +processBatch(batch) vector~TransactionResult~
    }

    ITransactionObserver <|-- AuditLoggingObserver
    ITransactionObserver <|-- LatencyTelemetryObserver
    ITransactionObserver <|-- AlertDispatchObserver

    TransactionEngine o-- ITransactionObserver : Dispatches
    TransactionEngine o-- IRiskScoringStrategy : Evaluates
    TransactionEngine *-- TransactionProcessorPool : Executes
    TransactionProcessorPool *-- ConcurrentQueue : Buffers
```

---

## Object-Oriented Design (OOD) Principles

| Principle | How it is used | Where |
| :--- | :--- | :--- |
| **Encapsulation** | The C++ classes never hand out a full card number, CVV or PIN block. Callers only get a masked form such as `411111XXXXXX1111`. | [`IPaymentInstrument.hpp`](core-cpp/include/omnipay/instrument/IPaymentInstrument.hpp) |
| **Polymorphism** | The engine calls `authorize()`, `evaluate()` and `onTransactionCompleted()` through abstract interfaces, without knowing the concrete type. | [`TransactionEngine.cpp`](core-cpp/src/engine/TransactionEngine.cpp) |
| **Inheritance** | Credit card, debit card, NFC token and QR wallet share the checksum and masking helpers and add their own rules and fees. | [`CreditCardPayment.hpp`](core-cpp/include/omnipay/instrument/CreditCardPayment.hpp), [`NFCTokenPayment.hpp`](core-cpp/include/omnipay/instrument/NFCTokenPayment.hpp) |
| **RAII** | Smart pointers own the memory, lock guards release the locks, and the pool joins its threads in the destructor. CI checks the tests for leaks and data races. | [`TransactionProcessorPool.cpp`](core-cpp/src/concurrency/TransactionProcessorPool.cpp), [`ConcurrentQueue.hpp`](core-cpp/include/omnipay/concurrency/ConcurrentQueue.hpp) |

---

## Design Patterns

### Factory (`PaymentInstrumentFactory`)
Creates a payment instrument from typed arguments, or from a map of text values. It does not check the card itself: the engine calls `validate()` before it authorizes a payment.

### Strategy (`IRiskScoringStrategy`)
Each rule gives a score from 0 to 100, and rules can be swapped at run time.

- `VelocityCheckStrategy` counts payments per account. The 4th payment within 60 seconds is challenged and the 5th is declined. More than 3,000.00 in 10 minutes is marked for review.
- `GeoAnomalyStrategy` measures the distance from the previous payment with the Haversine formula. A jump of more than 15 km at over 800 km/h is declined.
- `CompositeRiskStrategy` takes the weighted average of its rules: below 30 is approved, below 70 gets a 3DS challenge, below 85 is marked for review, and anything higher is declined. If one rule declines a payment, the rest are skipped.

### Observer (`ITransactionObserver`)
- `AuditLoggingObserver` keeps the latest 50,000 audit entries, with masked identifiers. It has not been checked against PCI DSS, ISO 8583 or any other standard.
- `LatencyTelemetryObserver` counts payments and works out latency percentiles over the latest 100,000 of them.
- `AlertDispatchObserver` calls a function of your choice when a payment looks risky or fails.

---

## Concurrency

- **`ConcurrentQueue<T>`** is a bounded queue that uses a mutex and two condition variables. A full queue makes the sender wait. Shutting it down wakes every waiting thread.
- **`TransactionProcessorPool`** runs the worker threads, one per logical core unless you choose a number. Each task returns a `std::future`.
- The risk rules, the audit log and the latency figures each have one lock that all workers share. The [results](#benchmark-results) show what that costs as workers are added.

---

## Money

Amounts are whole cents in an `int64_t`, wrapped in a small [`Money`](core-cpp/include/omnipay/money.hpp) type. Fees are rounded to the nearest cent, and half a cent rounds away from zero.

Every currency is treated as having two decimals, so currencies such as the yen are not handled correctly.

---

## Mobile SDK Code (Untested)

> **Nothing in this repository builds or tests the Android and iOS code.** It is a sketch of how a client could use the engine. Do not use it for real payments.

Known gaps, found by reading the code:

- **Android reports every payment as approved.** `OmniPayClient` ignores the engine's answer. The latency it returns is a fixed number, not a measurement.
- **The Android bridge is not connected.** No build file creates the `omnipay_jni` library, and the bridge ignores the payment it receives and always processes the same test card.
- **iOS does not use the C++ engine.** `OmniPayManager` approves any card that passes its own format checks. Nothing calls `OmniPayBridge.mm`.
- **The offline queue is never sent.** Syncing empties it and reports success on both platforms.
- **The Android token storage is not secure.** It uses AES-256-GCM with the same nonce every time, which breaks the encryption, and it does not use the hardware keystore.
- **iOS defines `OmniPayCheckoutViewController` twice**, so it probably does not link.
- **Amounts are still `double`** in both mobile APIs. The iOS bridge rounds them to whole cents.
- **Accessibility has not been checked** against WCAG or any other standard.

The code is in [`android-sdk/`](android-sdk/), [`ios-objc-sdk/`](ios-objc-sdk/) and [`core-cpp/jni/`](core-cpp/jni/).

---

## Benchmark Results

These numbers say how fast this code runs on one machine, and nothing more. Everything stays in memory: nothing is saved, nothing goes over a network and approvals are simulated. A real payment system has to do all of that.

<!-- benchmark:start (written by scripts/run_benchmarks.py, do not edit by hand) -->
**Linux x64:** AMD EPYC 9V45 96-Core Processor, 4 logical cores, 15.6 GB RAM, g++ 15.2, Release build, 2026-12-24. Each row is 5 runs of at least 2.0 seconds. The risk rules declined 92 of 8,530,000 payments.

| Workers | Payments per second (median) | Slowest to fastest run | p50 | p95 | p99 | p99, all runs | Peak memory |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | **103,000** | 93,700 to 109,300 | 4 µs | 7 µs | 11 µs | 11 to 12 µs | 58 MB |
| 2 | **156,800** | 152,900 to 160,300 | 6 µs | 15 µs | 23 µs | 22 to 23 µs | 63 MB |
| 4 | **194,800** | 191,800 to 197,500 | 8 µs | 30 µs | 64 µs | 64 to 65 µs | 63 MB |
| 8 | **220,400** | 212,800 to 228,400 | 9 µs | 87 µs | 165 µs | 163 to 177 µs | 63 MB |
| 16 | **166,800** | 159,800 to 171,100 | 7 µs | 153 µs | 298 µs | 281 to 311 µs | 64 MB |

**Windows x64:** Intel(R) Xeon(R) Platinum 8370C CPU @ 2.80GHz, 4 logical cores, 16.0 GB RAM, MSVC 19.52, Release build, 2026-12-24. Each row is 5 runs of at least 2.0 seconds. The risk rules declined 80 of 4,300,000 payments.

| Workers | Payments per second (median) | Slowest to fastest run | p50 | p95 | p99 | p99, all runs | Peak memory |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | **41,900** | 41,600 to 42,300 | 12 µs | 18 µs | 24 µs | 23 to 26 µs | 58 MB |
| 2 | **69,700** | 67,600 to 71,500 | 19 µs | 24 µs | 38 µs | 36 to 40 µs | 60 MB |
| 4 | **98,100** | 96,400 to 100,800 | 23 µs | 41 µs | 77 µs | 73 to 78 µs | 64 MB |
| 8 | **103,700** | 101,800 to 105,800 | 23 µs | 28 µs | 55 µs | 52 to 56 µs | 65 MB |
| 16 | **103,300** | 100,500 to 103,700 | 23 µs | 28 µs | 55 µs | 53 to 57 µs | 64 MB |
<!-- benchmark:end -->

- Both machines are GitHub Actions runners, but with different processors. The tables do not compare Linux with Windows.
- One extra thread hands payments to the workers, 10,000 at a time.
- p50, p95 and p99 are the time a payment spends inside a worker: half, 95% and 99% of the payments were at least that fast. Waiting in the queue is not included.
- Peak memory is the whole process, test payments included.
- Each run is a separate process. Expect different numbers when you run it again, above all on a shared machine such as GitHub's.

Every single run is in [`benchmark_reports/`](benchmark_reports/). CI fails if these tables and those files do not match.

To measure again, build the project as described below and run the first command. The second one puts the result into this README.

```bash
cmake --build build --config Release --target benchmark
python scripts/run_benchmarks.py build/benchmark_report.csv --publish
```

Or let GitHub do it: open the Actions tab, choose "Benchmark" and press "Run workflow". The table is on the summary page of the run.

---

## Build and Test

You need CMake 3.20 or newer, a C++17 compiler and Python 3. CI builds with g++ on Linux and Visual Studio on Windows.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

On Windows, `scripts\build_and_run.bat` finds Visual Studio and then builds, tests and measures in one go.

CI also treats compiler warnings as errors, runs the tests with ThreadSanitizer, AddressSanitizer and UndefinedBehaviorSanitizer, and checks the code with clang-tidy and ruff.

---

## Project Structure

```
omnipay-transaction-engine/
├── CMakeLists.txt                  # Top-level build, benchmark target and script tests
├── benchmark_reports/              # Every run behind the results tables
├── .github/workflows/
│   ├── ci.yml                      # Build, tests, run-time checks and lint
│   └── benchmark.yml               # Measures on GitHub's Linux and Windows machines
├── core-cpp/                       # The C++17 engine
│   ├── include/omnipay/
│   │   ├── money.hpp               # Whole-cent amounts
│   │   ├── types.hpp               # Statuses, payment data and results
│   │   ├── instrument/             # Credit card, debit card, NFC token, QR wallet, factory
│   │   ├── risk/                   # Velocity, location and composite rules
│   │   ├── observer/               # Audit log, latency figures, alerts
│   │   ├── concurrency/            # Queue and worker pool
│   │   └── engine/                 # TransactionEngine, which ties it all together
│   ├── src/                        # Implementation files
│   ├── tests/test_main.cpp         # Unit tests
│   ├── benchmarks/benchmark_suite.cpp  # Measures one run
│   └── jni/omnipay_jni.cpp         # Android bridge (untested)
├── android-sdk/                    # Android SDK code (untested)
├── ios-objc-sdk/                   # iOS SDK code (untested)
└── scripts/
    ├── build_and_run.bat           # Builds, tests and measures on Windows
    ├── run_benchmarks.py           # Repeats the benchmark and writes the results tables
    └── test_run_benchmarks.py      # Tests for that script
```
