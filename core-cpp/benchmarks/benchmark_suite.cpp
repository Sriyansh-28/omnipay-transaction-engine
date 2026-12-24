// Measures how many payments per second the engine handles with a given number of workers.
//
// Everything stays in memory. Nothing is saved, nothing goes over a network and approvals are
// simulated. The result says how fast this code runs on one machine, and nothing more.
//
// One call does one run. scripts/run_benchmarks.py repeats it, each time in a new process so that
// one run cannot affect the next, and works out the medians.

#include <algorithm>
#include <chrono>
#include <cstdint>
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

struct Options {
    size_t workers{4};
    double seconds{2.0};
    size_t batch{10000};
};

struct Result {
    size_t payments{0};
    size_t approved{0};
    double seconds{0.0};
    // Time each payment spent inside a worker, in microseconds, fastest first.
    // Waiting in the queue is not included.
    std::vector<uint64_t> latencies;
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
        const uint64_t row = account / 100;
        const uint64_t column = account % 100;
        ctx.location.latitude = 30.0 + static_cast<double>(row) / 10.0;
        ctx.location.longitude = -120.0 + static_cast<double>(column) / 10.0;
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

// The most memory this process has used so far, test data included. Empty if it cannot be measured.
std::optional<double> peakMemoryMb() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) {
        return static_cast<double>(counters.PeakWorkingSetSize) / (1024.0 * 1024.0);
    }
#elif defined(__linux__)
    std::ifstream status("/proc/self/status");
    for (std::string line; std::getline(status, line);) {
        if (line.rfind("VmHWM:", 0) == 0) {
            return std::stod(line.substr(6)) / 1024.0; // The kernel reports kB
        }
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

Result measure(const Options& options) {
    TransactionEngineConfig config;
    config.workerThreads = options.workers;
    TransactionEngine engine(config);
    Workload workload;
    Result result;
    double warmupSeconds = 0.0;

    while (result.seconds < options.seconds) {
        const Batch batch = workload.nextBatch(options.batch); // Making the payments is not timed

        const auto start = std::chrono::steady_clock::now();
        const auto finished = engine.processBatch(batch);
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

        // The first batches still fill the account history and the audit log, so they do not count.
        if (warmupSeconds < options.seconds / 5.0) {
            warmupSeconds += elapsed;
            continue;
        }

        result.seconds += elapsed;
        result.payments += finished.size();
        for (const auto& payment : finished) {
            result.latencies.push_back(payment.latencyMicros);
            if (payment.status == TransactionStatus::AUTHORIZED) {
                ++result.approved;
            }
        }
    }

    std::sort(result.latencies.begin(), result.latencies.end());
    return result;
}

// Prints one "name,value" line for each fact. run_benchmarks.py uses the names as they are.
void print(const Options& options, const Result& result) {
    const auto percentile = [&result](size_t percent) {
        return result.latencies[(result.latencies.size() * percent + 99) / 100 - 1];
    };

    std::cout << std::fixed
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
              << "Workers," << options.workers << '\n'
              << "Payments," << result.payments << '\n'
              << "Approved," << result.approved << '\n'
              << "Seconds," << std::setprecision(4) << result.seconds << '\n'
              << "Payments per second," << std::setprecision(1)
              << static_cast<double>(result.payments) / result.seconds << '\n'
              << "p50 (us)," << percentile(50) << '\n'
              << "p95 (us)," << percentile(95) << '\n'
              << "p99 (us)," << percentile(99) << '\n'
              << "Slowest (us)," << result.latencies.back() << '\n'
              << "Peak memory (MB),";
    if (const auto memory = peakMemoryMb()) {
        std::cout << *memory;
    }
    std::cout << std::endl;
}

Options parseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; i += 2) {
        const std::string name = argv[i];
        if (i + 1 == argc) {
            throw std::invalid_argument("Missing value for " + name);
        }
        const std::string value = argv[i + 1];
        if (name == "--workers") {
            options.workers = std::stoul(value);
        } else if (name == "--seconds") {
            options.seconds = std::stod(value);
        } else if (name == "--batch") {
            options.batch = std::stoul(value);
        } else {
            throw std::invalid_argument("Unknown option " + name);
        }
    }
    if (options.workers < 1 || !(options.seconds > 0.0) || options.batch < 1) {
        throw std::invalid_argument("--workers, --seconds and --batch must be more than zero");
    }
    return options;
}

int main(int argc, char** argv) {
    try {
        const Options options = parseOptions(argc, argv);
        print(options, measure(options));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << "\n"
                  << "Usage: omnipay_benchmarks [--workers N] [--seconds S] [--batch N]" << std::endl;
        return 1;
    }
}
