#include <iostream>
#include <string>
#include <memory>
#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>
#include <algorithm>
#include <thread>

#include "httplib.h"
#include "json.hpp"

#include "limiter/limiter.h"
#include "limiter/token_bucket.h"
#include "limiter/fixed_window.h"
#include "limiter/sliding_window.h"
#include "store/redis_client.h"

using json = nlohmann::json;

// Thread-safe metrics helper
struct ServerMetrics {
    std::atomic<long long> total_requests{0};
    std::atomic<long long> allowed_requests{0};
    std::atomic<long long> rejected_requests{0};
    
    std::mutex rps_mu;
    std::vector<std::chrono::steady_clock::time_point> request_timestamps;

    void RecordRequest(bool allowed) {
        total_requests++;
        if (allowed) {
            allowed_requests++;
        } else {
            rejected_requests++;
        }

        std::lock_guard<std::mutex> lock(rps_mu);
        request_timestamps.push_back(std::chrono::steady_clock::now());
    }

    double CalculateRPS() {
        std::lock_guard<std::mutex> lock(rps_mu);
        auto now = std::chrono::steady_clock::now();
        // Clean up old timestamps (older than 2 seconds)
        auto cutoff = now - std::chrono::seconds(2);
        auto it = std::lower_bound(request_timestamps.begin(), request_timestamps.end(), cutoff);
        if (it != request_timestamps.begin()) {
            request_timestamps.erase(request_timestamps.begin(), it);
        }
        
        if (request_timestamps.empty()) return 0.0;
        return static_cast<double>(request_timestamps.size()) / 2.0;
    }
};

ServerMetrics metrics;

// Simple helper to set CORS headers
void set_cors_headers(httplib::Response& res) {
    res.set_header("Access-Control-Allow-Origin", "*");
    res.set_header("Access-Control-Allow-Methods", "POST, GET, OPTIONS");
    res.set_header("Access-Control-Allow-Headers", "Content-Type");
}

// Embedded simple HTML UI to avoid Node/NPM version requirements
const char* HTML_DASHBOARD = R"html(
<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>C++ Rate Limiter Dashboard</title>
    <style>
        body {
            background-color: #0b0f19;
            color: #f8fafc;
            font-family: system-ui, -apple-system, sans-serif;
            margin: 0;
            padding: 30px 20px;
            display: flex;
            flex-direction: column;
            align-items: center;
        }
        .container {
            max-width: 900px;
            width: 100%;
        }
        .header {
            text-align: center;
            margin-bottom: 30px;
        }
        .header h1 {
            margin: 0;
            font-size: 2.2rem;
            font-weight: 800;
            background: linear-gradient(135deg, #a5b4fc, #6366f1, #3b82f6);
            -webkit-background-clip: text;
            background-clip: text;
            -webkit-text-fill-color: transparent;
        }
        .header p {
            color: #94a3b8;
            margin: 5px 0 0 0;
        }
        .grid {
            display: grid;
            grid-template-columns: 1.2fr 1fr;
            gap: 20px;
        }
        @media (max-width: 768px) {
            .grid { grid-template-columns: 1fr; }
        }
        .card {
            background-color: #131a2c;
            padding: 22px;
            border-radius: 12px;
            border: 1px solid #242f4c;
        }
        .card h2 {
            margin-top: 0;
            font-size: 1.15rem;
            font-weight: 600;
            border-bottom: 1px solid #242f4c;
            padding-bottom: 10px;
            color: #e2e8f0;
        }
        .metrics-grid {
            display: grid;
            grid-template-columns: 1fr 1fr;
            gap: 15px;
            margin-top: 15px;
        }
        .metric-item {
            background-color: #1b243c;
            padding: 15px;
            border-radius: 8px;
            border: 1px solid #242f4c;
        }
        .metric-label {
            color: #94a3b8;
            font-size: 0.8rem;
            font-weight: 500;
            text-transform: uppercase;
        }
        .metric-value {
            font-size: 1.8rem;
            font-weight: 700;
            margin-top: 5px;
        }
        .form-group {
            margin-bottom: 12px;
        }
        label {
            display: block;
            margin-bottom: 5px;
            font-size: 0.85rem;
            color: #94a3b8;
        }
        input, select {
            width: 100%;
            padding: 10px;
            border-radius: 6px;
            border: 1px solid #242f4c;
            background-color: #1b243c;
            color: white;
            box-sizing: border-box;
            font-size: 0.95rem;
        }
        input:focus, select:focus {
            outline: none;
            border-color: #6366f1;
        }
        button {
            width: 100%;
            padding: 12px;
            background-color: #6366f1;
            color: white;
            border: none;
            border-radius: 6px;
            font-weight: bold;
            font-size: 1rem;
            cursor: pointer;
            margin-top: 10px;
            transition: background-color 0.2s;
        }
        button:hover {
            background-color: #4f46e5;
        }
        .result-box {
            margin-top: 15px;
            padding: 12px;
            border-radius: 6px;
            font-weight: 600;
            display: none;
            text-align: center;
        }
        .result-box.allowed {
            background-color: rgba(16, 185, 129, 0.1);
            color: #10b981;
            border: 1px solid rgba(16, 185, 129, 0.3);
        }
        .result-box.blocked {
            background-color: rgba(239, 68, 68, 0.1);
            color: #ef4444;
            border: 1px solid rgba(239, 68, 68, 0.3);
        }
        .log-list {
            list-style: none;
            padding: 0;
            margin: 0;
            max-height: 180px;
            overflow-y: auto;
            font-size: 0.85rem;
        }
        .log-item {
            padding: 8px 5px;
            border-bottom: 1px solid #242f4c;
            display: flex;
            justify-content: space-between;
            align-items: center;
        }
        .badge {
            padding: 2px 8px;
            border-radius: 12px;
            font-size: 0.75rem;
            font-weight: 600;
        }
        .badge.allowed {
            background-color: rgba(16, 185, 129, 0.15);
            color: #10b981;
        }
        .badge.blocked {
            background-color: rgba(239, 68, 68, 0.15);
            color: #ef4444;
        }
    </style>
</head>
<body>
    <div class="container">
        <div class="header">
            <h1>Distributed Rate Limiter Console</h1>
            <p>C++ Engine Core Telemetry & Simulation Page</p>
            <div id="live-clock" style="margin-top: 15px; font-size: 1.1rem; font-weight: 700; color: #38bdf8; background-color: #131a2c; display: inline-block; padding: 8px 18px; border-radius: 20px; border: 1px solid #242f4c; font-family: monospace; letter-spacing: 0.5px;">System Clock: --:--:--.--</div>
        </div>

        <div class="grid">
            <!-- Left Column: Metrics -->
            <div class="card">
                <h2>Real-time Telemetry</h2>
                <div class="metrics-grid">
                    <div class="metric-item">
                        <span class="metric-label">Total Requests</span>
                        <div id="metric-total" class="metric-value">0</div>
                    </div>
                    <div class="metric-item">
                        <span class="metric-label">Throughput</span>
                        <div id="metric-rps" class="metric-value" style="color: #fbbf24;">0.0 rps</div>
                    </div>
                    <div class="metric-item">
                        <span class="metric-label">Allowed Hits</span>
                        <div id="metric-allowed" class="metric-value" style="color: #10b981;">0</div>
                    </div>
                    <div class="metric-item">
                        <span class="metric-label">Blocked Hits</span>
                        <div id="metric-blocked" class="metric-value" style="color: #ef4444;">0</div>
                    </div>
                </div>
            </div>

            <!-- Right Column: Simulator -->
            <div class="card">
                <h2>Interactive Request Simulator</h2>
                <form id="sim-form">
                    <div class="form-group">
                        <label>Identifier (Client IP / API Key)</label>
                        <input type="text" id="sim-id" value="client_123" required>
                    </div>
                    <div class="form-group">
                        <label>Rate Limiting Algorithm</label>
                        <select id="sim-algo">
                            <option value="token_bucket">Token Bucket (Refill rate)</option>
                            <option value="fixed_window">Fixed Window (Discrete window)</option>
                            <option value="sliding_window">Sliding Window Log (Strict window)</option>
                        </select>
                    </div>
                    <div style="display: flex; gap: 10px; margin-bottom: 12px;">
                        <div style="flex: 1;">
                            <label>Limit (Requests)</label>
                            <input type="number" id="sim-limit" value="10" min="1" required>
                        </div>
                        <div style="flex: 1;">
                            <label>Window (Seconds)</label>
                            <input type="number" id="sim-window" value="60" min="1" required>
                        </div>
                    </div>
                    <button type="submit">Fire API Call</button>
                </form>
                
                <div id="sim-result" class="result-box"></div>
            </div>
        </div>

        <!-- Simulator Logs -->
        <div class="card" style="margin-top: 20px;">
            <h2>Simulation Logs (Recent requests)</h2>
            <ul id="log-list" class="log-list">
                <li style="color: #64748b; font-style: italic; text-align: center; padding: 20px;">No requests fired yet. Submit the form above to trigger rate limit checks.</li>
            </ul>
        </div>
    </div>

    <script>
        // Update live ticking clock with milliseconds
        function updateClock() {
            const now = new Date();
            const hours = String(now.getHours()).padStart(2, '0');
            const minutes = String(now.getMinutes()).padStart(2, '0');
            const seconds = String(now.getSeconds()).padStart(2, '0');
            const milliseconds = String(now.getMilliseconds()).padStart(3, '0').slice(0, 2);
            document.getElementById('live-clock').innerText = `System Clock: ${hours}:${minutes}:${seconds}.${milliseconds}`;
        }
        setInterval(updateClock, 50);
        updateClock();

        // Poll backend metrics
        async function updateMetrics() {
            try {
                const res = await fetch('/metrics');
                if (res.ok) {
                    const data = await res.json();
                    document.getElementById('metric-total').innerText = data.total_requests;
                    document.getElementById('metric-rps').innerText = data.requests_per_sec.toFixed(1) + ' rps';
                    document.getElementById('metric-allowed').innerText = data.allowed;
                    document.getElementById('metric-blocked').innerText = data.rejected;
                }
            } catch (err) {}
        }
        setInterval(updateMetrics, 1000);
        updateMetrics();

        // Handle simulation submission
        const logEntries = [];
        document.getElementById('sim-form').addEventListener('submit', async (e) => {
            e.preventDefault();
            const id = document.getElementById('sim-id').value;
            const algo = document.getElementById('sim-algo').value;
            const limit = parseInt(document.getElementById('sim-limit').value);
            const windowSec = parseInt(document.getElementById('sim-window').value);
            const resultBox = document.getElementById('sim-result');

            try {
                const res = await fetch('/check', {
                    method: 'POST',
                    headers: { 'Content-Type': 'application/json' },
                    body: JSON.stringify({
                        identifier: id,
                        limit: limit,
                        window: windowSec,
                        algorithm: algo
                    })
                });

                const data = await res.json();
                resultBox.style.display = 'block';
                if (data.allowed) {
                    resultBox.className = 'result-box allowed';
                    resultBox.innerText = `ALLOWED | Remaining Calls: ${data.remaining}`;
                } else {
                    resultBox.className = 'result-box blocked';
                    resultBox.innerText = `BLOCKED (429) | Retry After: ${data.retry_after}s`;
                }

                // Append log
                const logList = document.getElementById('log-list');
                if (logEntries.length === 0) logList.innerHTML = '';
                
                const now = new Date();
                const hours = String(now.getHours()).padStart(2, '0');
                const minutes = String(now.getMinutes()).padStart(2, '0');
                const seconds = String(now.getSeconds()).padStart(2, '0');
                const milliseconds = String(now.getMilliseconds()).padStart(3, '0').slice(0, 2);
                const time = `${hours}:${minutes}:${seconds}.${milliseconds}`;
                
                const logHTML = `
                    <li class="log-item">
                        <span>[${time}] ID: <strong>${id}</strong> via <em>${algo}</em> (Limit: ${limit}/${windowSec}s)</span>
                        <span class="badge ${data.allowed ? 'allowed' : 'blocked'}">${data.allowed ? 'ALLOWED' : 'BLOCKED'}</span>
                    </li>
                `;
                logList.insertAdjacentHTML('afterbegin', logHTML);
                logEntries.push(1);
                
                if (logList.children.length > 5) {
                    logList.lastElementChild.remove();
                }

                updateMetrics();
            } catch (err) {
                alert('Failed to connect to the Rate Limiter microservice.');
            }
        });
    </script>
</body>
</html>
)html";

int main(int argc, char* argv[]) {
    // Default config values
    std::string store_type = "memory"; // "memory" or "redis"
    std::string default_algo = "token_bucket";
    std::string redis_host = "127.0.0.1";
    int redis_port = 6379;
    int port = 8080;

    // Command line parsing
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg.rfind("--store=", 0) == 0) {
            store_type = arg.substr(8);
        } else if (arg.rfind("--algo=", 0) == 0) {
            default_algo = arg.substr(7);
        } else if (arg.rfind("--redis-host=", 0) == 0) {
            redis_host = arg.substr(13);
        } else if (arg.rfind("--redis-port=", 0) == 0) {
            redis_port = std::stoi(arg.substr(13));
        } else if (arg.rfind("--port=", 0) == 0) {
            port = std::stoi(arg.substr(7));
        }
    }

    std::cout << "Starting Rate Limiter Server..." << std::endl;
    std::cout << "Store type  : " << store_type << std::endl;
    std::cout << "Default algo: " << default_algo << std::endl;
    std::cout << "Port        : " << port << std::endl;

    std::shared_ptr<RedisClient> redis_client = nullptr;
    if (store_type == "redis") {
        redis_client = std::make_shared<RedisClient>();
        std::cout << "Connecting to Redis at " << redis_host << ":" << redis_port << "..." << std::endl;
        if (redis_client->Connect(redis_host, redis_port)) {
            std::cout << "Connected to Redis successfully." << std::endl;
        } else {
            std::cerr << "Warning: Failed to connect to Redis. Falling back to local In-Memory mode." << std::endl;
        }
    }

    // Initialize limiters
    auto tb_limiter = std::make_shared<TokenBucketLimiter>(redis_client);
    auto fw_limiter = std::make_shared<FixedWindowLimiter>(redis_client);
    auto sw_limiter = std::make_shared<SlidingWindowLimiter>(redis_client);

    httplib::Server svr;

    // Handle preflight OPTIONS requests
    svr.Options("/(.*)", [](const httplib::Request&, httplib::Response& res) {
        set_cors_headers(res);
        res.status = 200;
    });

    // Root endpoint serving the embedded HTML dashboard directly
    svr.Get("/", [=](const httplib::Request&, httplib::Response& res) {
        res.set_content(HTML_DASHBOARD, "text/html");
    });

    // Check endpoint
    svr.Post("/check", [=](const httplib::Request& req, httplib::Response& res) {
        set_cors_headers(res);

        std::string identifier = req.remote_addr;
        int limit = 10;
        int window = 60;
        std::string algo = default_algo;

        // Parse JSON body if present
        if (!req.body.empty()) {
            try {
                auto body = json::parse(req.body);
                if (body.contains("identifier") && body["identifier"].is_string()) {
                    identifier = body["identifier"].get<std::string>();
                }
                if (body.contains("limit") && body["limit"].is_number_integer()) {
                    limit = body["limit"].get<int>();
                }
                if (body.contains("window") && body["window"].is_number_integer()) {
                    window = body["window"].get<int>();
                }
                if (body.contains("algorithm") && body["algorithm"].is_string()) {
                    algo = body["algorithm"].get<std::string>();
                }
            } catch (...) {
                // Invalid JSON, default back to IP and standard limits
            }
        }

        // Select rate limiting algorithm
        std::shared_ptr<Limiter> limiter;
        if (algo == "fixed_window") {
            limiter = fw_limiter;
        } else if (algo == "sliding_window") {
            limiter = sw_limiter;
        } else {
            limiter = tb_limiter; // fallback
        }

        // Run rate limiting evaluation
        LimitResult result = limiter->Allow(identifier, limit, window);
        metrics.RecordRequest(result.allowed);

        // Standard rate limiter headers
        res.set_header("X-RateLimit-Limit", std::to_string(limit));
        res.set_header("X-RateLimit-Remaining", std::to_string(result.remaining));
        
        long long now_sec = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()
        ).count();
        res.set_header("X-RateLimit-Reset", std::to_string(now_sec + result.retry_after.count()));

        json response_json;
        response_json["allowed"] = result.allowed;
        response_json["remaining"] = result.remaining;

        if (result.allowed) {
            res.status = 200;
            response_json["retry_after"] = 0;
        } else {
            res.status = 429;
            res.set_header("Retry-After", std::to_string(result.retry_after.count()));
            response_json["retry_after"] = result.retry_after.count();
        }

        res.set_content(response_json.dump(), "application/json");
    });

    // Metrics endpoint
    svr.Get("/metrics", [](const httplib::Request&, httplib::Response& res) {
        set_cors_headers(res);

        json response_json;
        response_json["total_requests"] = metrics.total_requests.load();
        response_json["allowed"] = metrics.allowed_requests.load();
        response_json["rejected"] = metrics.rejected_requests.load();
        response_json["requests_per_sec"] = metrics.CalculateRPS();

        res.status = 200;
        res.set_content(response_json.dump(), "application/json");
    });

    std::cout << "Listening on port " << port << "..." << std::endl;
    if (!svr.listen("0.0.0.0", port)) {
        std::cerr << "Error: Could not listen on port " << port << std::endl;
        return 1;
    }

    return 0;
}
