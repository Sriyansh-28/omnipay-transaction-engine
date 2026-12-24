// Measures how many payments per second the engine handles with different numbers of workers.
//
// Everything stays in memory. Nothing is saved, nothing goes over a network and approvals are
// simulated. The result says how fast this code runs on one machine, and nothing more.
//
// scripts/run_benchmarks.py checks the report and works out the medians.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "omnipay/engine/TransactionEngine.hpp"

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

using namespace omnipay;
using Batch = std::vector<std::pair<TransactionContext, std::shared_ptr<IPaymentInstrument>>>;

constexpr size_t kWorkerCounts[] = {1, 2, 4, 8, 16};

struct Options {
    int runs{5};
    double seconds{2.0};
    size_t batch{10000};
    std::string output{"benchmark_report.csv"};
};

struct RunResult {
    size_t workers{0};
    int run{0};
    size_t payments{0};
    size_t approved{0};
    double seconds{0.0};
    // Time inside a worker, in whole microseconds. Waiting in the queue is not included.
    uint64_t p50{0};
    uint64_t p95{0};
    uint64_t p99{0};
    uint64_t slowest{0};
    std::optional<double> memoryMb;
};

// Makes ordinary traffic: 10,000 accounts that each pay from one fixed place, about once every
// eight minutes of simulated time. Bursts and long jumps would be refused by the risk rules,
// and a refused payment skips part of the work.
class Workload {
public:
    Batch nextBatch(size_t size) {
        Batch batch;
        batch.reserve(size);
        for (size_t i = 0; i < size; ++i) {
            batch.push_back(nextPayment());
        }
        return batch;
    }

private:
    Batch::value_type nextPayment() {
        const uint64_t account = random_() % 10000;
        time_ += std::chrono::milliseconds(50);
        ++count_;

        TransactionContext ctx;
        ctx.transactionId = "TX-BENCH-" + std::to_string(count_);
        ctx.accountId = "ACC-" + std::to_string(account);
        ctx.merchantId = "MERCH-ONLINE-001";
        ctx.terminalId = "TERM-MOBILE-99";
        ctx.amount = Money::fromCents(static_cast<int64_t>(500 + random_() % 84501)); // 5.00 to 850.00
        ctx.location.latitude = 30.0 + static_cast<double>(account % 100) / 10.0;
        ctx.location.longitude = -120.0 + static_cast<double>(account / 100) / 10.0;
        ctx.timestamp = time_;

        std::shared_ptr<IPaymentInstrument> instrument;
        switch (random_() % 4) {
            case 0:
                ctx.instrumentType = InstrumentType::CREDIT_CARD;
                instrument = PaymentInstrumentFactory::createCreditCard(
                    "4111111111111111", "Mock Cardholder", 12, 2028, "123", "94105");
                break;
            case 1:
                ctx.instrumentType = InstrumentType::DEBIT_CARD;
                instrument = PaymentInstrumentFactory::createDebitCard(
                    "4111111111111111", "Mock Cardholder", 12, 2028, "PIN_ENC_OK");
                break;
            case 2:
                ctx.instrumentType = InstrumentType::NFC_TOKEN;
                instrument = PaymentInstrumentFactory::createNFCToken(
                    "4888888888888888", "40010075050", "DYNAMIC_EMV_ARQC");
                break;
            default:
                ctx.instrumentType = InstrumentType::QR_WALLET;
                instrument = PaymentInstrumentFactory::createQRWallet(
                    "00020101021226480014com.omnipay.qr0110TESTSTORE", "USR_MOCK_" + std::to_string(account));
                break;
        }
        return {std::move(ctx), std::move(instrument)};
    }

    std::mt19937_64 random_{1337}; // Fixed seed: every run gets the same payments
    std::chrono::system_clock::time_point time_{std::chrono::system_clock::now()};
    uint64_t count_{0};
};

// Memory the whole process uses right now, test data included. Empty if it cannot be measured.
std::optional<double> processMemoryMb() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) {
        return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
    }
#elif defined(__linux__)
    std::ifstream statm("/proc/self/statm");
    double totalPages = 0.0;
    double residentPages = 0.0;
    if (statm >> totalPages >> residentPages) {
        return residentPages * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
    }
#endif
    return std::nullopt;
}

std::string cpuName() {
#if defined(_WIN32)
    char name[128] = "";
    DWORD size = sizeof(name);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     "ProcessorNameString", RRF_RT_REG_SZ, nullptr, name, &size) == ERROR_SUCCESS) {
        return name;
    }
#elif defined(__linux__)
    std::ifstream cpuinfo("/proc/cpuinfo");
    for (std::string line; std::getline(cpuinfo, line);) {
        const size_t colon = line.find(": ");
        if (line.rfind("model name", 0) == 0 && colon != std::string::npos) {
            return line.substr(colon + 2);
        }
    }
#endif
    return "unknown";
}

std::string installedMemoryGb() {
    double bytes = 0.0;
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status)) {
        bytes = static_cast<double>(status.ullTotalPhys);
    }
#elif defined(__linux__)
    bytes = static_cast<double>(sysconf(_SC_PHYS_PAGES)) * static_cast<double>(sysconf(_SC_PAGESIZE));
#endif
    if (bytes <= 0.0) {
        return "unknown";
    }
    std::ostringstream text;
    text << std::fixed << std::setprecision(1) << bytes / (1024.0 * 1024.0 * 1024.0);
    return text.str();
}

std::string systemName() {
#if defined(_WIN32)
    std::string name = "Windows";
#elif defined(__linux__)
    std::string name = "Linux";
#else
    std::string name = "other";
#endif
#if defined(_M_X64) || defined(__x86_64__)
    name += " x64";
#elif defined(_M_ARM64) || defined(__aarch64__)
    name += " arm64";
#endif
    return name;
}

std::string compilerName() {
    std::ostringstream name;
#if defined(__clang__)
    name << "clang " << __clang_major__ << '.' << __clang_minor__;
#elif defined(__GNUC__)
    name << "g++ " << __GNUC__ << '.' << __GNUC_MINOR__;
#elif defined(_MSC_VER)
    name << "MSVC " << _MSC_VER / 100 << '.' << _MSC_VER % 100;
#else
    name << "unknown";
#endif
    return name.str();
}

std::string currentUtcTime() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    std::ostringstream text;
    text << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return text.str();
}

RunResult measure(size_t workers, int run, const Options& options) {
    TransactionEngineConfig config;
    config.workerThreads = workers;
    TransactionEngine engine(config);
    Workload workload;

    RunResult result;
    result.workers = workers;
    result.run = run;
    std::vector<uint64_t> latencies;
    double warmupSeconds = 0.0;

    while (result.seconds < options.seconds) {
        const Batch batch = workload.nextBatch(options.batch); // Making the payments is not timed

        const auto start = std::chrono::steady_clock::now();
        const auto finished = engine.processBatch(batch);
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

        // The engine is slower until it has seen most accounts, so the first batches do not count.
        if (warmupSeconds < options.seconds / 5.0) {
            warmupSeconds += elapsed;
            continue;
        }

        result.seconds += elapsed;
        result.payments += finished.size();
        for (const auto& payment : finished) {
            latencies.push_back(payment.latencyMicros);
            if (payment.status == TransactionStatus::AUTHORIZED) {
                ++result.approved;
            }
        }
    }

    std::sort(latencies.begin(), latencies.end());
    const auto percentile = [&latencies](size_t percent) {
        return latencies[(latencies.size() * percent + 99) / 100 - 1];
    };
    result.p50 = percentile(50);
    result.p95 = percentile(95);
    result.p99 = percentile(99);
    result.slowest = latencies.back();
    result.memoryMb = processMemoryMb();
    return result;
}

void writeReport(const Options& options, const std::vector<RunResult>& results) {
    std::ofstream out(options.output);
    out << "OmniPay benchmark report\n"
        << "Generated (UTC)," << currentUtcTime() << '\n'
        << "CPU,\"" << cpuName() << "\"\n"
        << "Logical cores," << std::thread::hardware_concurrency() << '\n'
        << "RAM (GB)," << installedMemoryGb() << '\n'
        << "System," << systemName() << '\n'
        << "Compiler," << compilerName() << '\n'
#if defined(NDEBUG)
        << "Build,Release\n"
#else
        << "Build,Debug\n"
#endif
        << "Payments per batch," << options.batch << '\n'
        << "\nWorkers,Run,Payments,Approved,Seconds,Payments per second,"
        << "p50 (us),p95 (us),p99 (us),Slowest (us),Memory (MB)\n"
        << std::fixed;

    for (const auto& r : results) {
        out << r.workers << ',' << r.run << ',' << r.payments << ',' << r.approved << ','
            << std::setprecision(4) << r.seconds << ','
            << std::setprecision(1) << static_cast<double>(r.payments) / r.seconds << ','
            << r.p50 << ',' << r.p95 << ',' << r.p99 << ',' << r.slowest << ',';
        if (r.memoryMb) {
            out << *r.memoryMb;
        }
        out << '\n';
    }

    out.close();
    if (!out) {
        throw std::runtime_error("Could not write " + options.output);
    }
}

Options parseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; i += 2) {
        const std::string name = argv[i];
        if (i + 1 == argc) {
            throw std::invalid_argument("Missing value for " + name);
        }
        const std::string value = argv[i + 1];
        if (name == "--runs") {
            options.runs = std::stoi(value);
        } else if (name == "--seconds") {
            options.seconds = std::stod(value);
        } else if (name == "--batch") {
            options.batch = std::stoul(value);
        } else if (name == "--output") {
            options.output = value;
        } else {
            throw std::invalid_argument("Unknown option " + name);
        }
    }
    if (options.runs < 1 || !(options.seconds > 0.0) || options.batch < 1) {
        throw std::invalid_argument("--runs, --seconds and --batch must be more than zero");
    }
    return options;
}

int main(int argc, char** argv) {
    try {
        const Options options = parseOptions(argc, argv);
        std::vector<RunResult> results;

        // One run of every worker count, then the next round. If the machine slows down for a
        // while, that hits every row of the table and not just the last one.
        for (int run = 1; run <= options.runs; ++run) {
            for (const size_t workers : kWorkerCounts) {
                results.push_back(measure(workers, run, options));
                const RunResult& r = results.back();
                std::cout << "Run " << run << " of " << options.runs << ", workers " << workers << ": "
                          << static_cast<uint64_t>(static_cast<double>(r.payments) / r.seconds)
                          << " payments per second, p99 " << r.p99 << " us" << std::endl;
            }
        }

        writeReport(options, results);
        std::cout << "Wrote " << options.output << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << "\n"
                  << "Usage: omnipay_benchmarks [--runs N] [--seconds S] [--batch N] [--output FILE]" << std::endl;
        return 1;
    }
}
