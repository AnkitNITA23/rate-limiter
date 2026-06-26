#include <mutex> // Include mutex first for Windows compatibility shims!
#include <iostream>
#include <vector>
#include <thread>
#include <chrono>
#include <numeric>
#include <algorithm>
#include <atomic>
#include <iomanip>

#include "httplib.h"
#include "json.hpp"

using json = nlohmann::json;

std::atomic<long long> total_requests{0};
std::atomic<long long> allowed_requests{0};
std::atomic<long long> blocked_requests{0};
std::atomic<long long> error_requests{0};

std::mutex latency_mu;
std::vector<double> latencies; // in milliseconds

void worker(const std::string& host, int port, int requests_per_thread, const std::string& algo) {
    httplib::Client cli(host, port);
    cli.set_keep_alive(true);
    cli.set_connection_timeout(0, 500000); // 500ms

    for (int i = 0; i < requests_per_thread; ++i) {
        auto start = std::chrono::steady_clock::now();
        
        json body;
        body["identifier"] = "load_test_ip_" + std::to_string(rand() % 20); // Simulates 20 distinct users
        body["limit"] = 100;
        body["window"] = 10;
        body["algorithm"] = algo;

        total_requests++;
        auto res = cli.Post("/check", body.dump(), "application/json");
        
        auto end = std::chrono::steady_clock::now();
        double elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();

        {
            std::lock_guard<std::mutex> lock(latency_mu);
            latencies.push_back(elapsed_ms);
        }

        if (res) {
            if (res->status == 200) {
                allowed_requests++;
            } else if (res->status == 429) {
                blocked_requests++;
            } else {
                error_requests++;
            }
        } else {
            error_requests++;
        }
    }
}

int main(int argc, char* argv[]) {
    std::string host = "127.0.0.1";
    int port = 8080;
    int num_threads = 10;
    int total_runs = 1000;
    std::string algo = "token_bucket";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg.rfind("--host=", 0) == 0) {
            host = arg.substr(7);
        } else if (arg.rfind("--port=", 0) == 0) {
            port = std::stoi(arg.substr(7));
        } else if (arg.rfind("--threads=", 0) == 0) {
            num_threads = std::stoi(arg.substr(10));
        } else if (arg.rfind("--requests=", 0) == 0) {
            total_runs = std::stoi(arg.substr(11));
        } else if (arg.rfind("--algo=", 0) == 0) {
            algo = arg.substr(7);
        }
    }

    int requests_per_thread = total_runs / num_threads;
    std::cout << "=============================================" << std::endl;
    std::cout << "        C++ Load Tester Running..." << std::endl;
    std::cout << "Target       : http://" << host << ":" << port << "/check" << std::endl;
    std::cout << "Algorithm    : " << algo << std::endl;
    std::cout << "Concurrency  : " << num_threads << " threads" << std::endl;
    std::cout << "Total Req    : " << total_runs << " (" << requests_per_thread << " per thread)" << std::endl;
    std::cout << "=============================================" << std::endl;

    auto start_time = std::chrono::steady_clock::now();

    std::vector<std::thread> threads;
    threads.reserve(num_threads);
    for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back(worker, host, port, requests_per_thread, algo);
    }

    for (auto& t : threads) {
        t.join();
    }

    auto end_time = std::chrono::steady_clock::now();
    double total_duration_sec = std::chrono::duration<double>(end_time - start_time).count();

    // Sort latencies to compute percentiles
    std::sort(latencies.begin(), latencies.end());

    double sum = std::accumulate(latencies.begin(), latencies.end(), 0.0);
    double avg_latency = latencies.empty() ? 0.0 : sum / latencies.size();
    
    double p50 = latencies.empty() ? 0.0 : latencies[latencies.size() * 0.50];
    double p95 = latencies.empty() ? 0.0 : latencies[latencies.size() * 0.95];
    double p99 = latencies.empty() ? 0.0 : latencies[latencies.size() * 0.99];
    double rps = total_requests.load() / total_duration_sec;

    std::cout << "\nResults:" << std::endl;
    std::cout << "---------------------------------------------" << std::endl;
    std::cout << "Duration            : " << std::fixed << std::setprecision(2) << total_duration_sec << " seconds" << std::endl;
    std::cout << "Total Requests      : " << total_requests.load() << std::endl;
    std::cout << "Allowed (200 OK)    : " << allowed_requests.load() << std::endl;
    std::cout << "Blocked (429 Limit) : " << blocked_requests.load() << std::endl;
    std::cout << "Errors/Timeouts     : " << error_requests.load() << std::endl;
    std::cout << "Throughput (RPS)    : " << std::fixed << std::setprecision(2) << rps << " req/sec" << std::endl;
    std::cout << "---------------------------------------------" << std::endl;
    std::cout << "Average Latency     : " << std::fixed << std::setprecision(2) << avg_latency << " ms" << std::endl;
    std::cout << "p50 (Median)        : " << p50 << " ms" << std::endl;
    std::cout << "p95 Latency         : " << p95 << " ms" << std::endl;
    std::cout << "p99 Latency         : " << p99 << " ms" << std::endl;
    std::cout << "=============================================" << std::endl;

    return 0;
}
