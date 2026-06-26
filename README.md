# High-Performance Distributed Rate Limiter with C++ Dashboard

A systems-level, distributed rate-limiting microservice built in **C++17**. The system supports **Token Bucket**, **Fixed Window**, and **Sliding Window Log** rate-limiting algorithms, with interchangeable **In-Memory** and **Redis** storage backends.

To prevent race conditions, the Redis storage backend leverages atomic transactions executed via custom Lua scripts. The system features a custom TCP socket-level Redis RESP client, zero heavy dependencies, a custom multi-threaded C++ load tester, and a lightweight **embedded HTML/JS dashboard served directly by the C++ engine**.

---

## Key Features

1. **Systems-Level C++ Performance**: Written in modern C++ with low memory footprint and high concurrency.
2. **Atomic Distributed Operations**: Uses atomic Lua scripts in Redis to execute limit checks in a single round-trip, preventing race conditions.
3. **Zero-Dependency Core**: Built without heavy external wrappers. It uses a custom RESP socket client to talk directly to Redis over TCP.
4. **Out-of-the-Box Windows Compatibility**: Fully shimmed to compile and run on outdated MinGW toolchains on Windows.
5. **No Node.js / NPM Dependencies**: The frontend dashboard is embedded inside the server executable as static HTML/JS and served directly on `GET /`. No node modules, Vite, or external bundlers are required!
6. **Built-in Load Tester**: A multi-threaded C++ load generator that makes concurrent requests and reports statistical latency percentiles (p50, p95, p99).

---

## System Architecture

```mermaid
flowchart TD
    Client[Browser / Dashboard] -->|GET / | Server1[C++ Limiter Server 1]
    Client -->|POST /check| Server1
    LoadTester[C++ Load Tester] -->|Concurrent Load| Server2[C++ Limiter Server 2]
    
    Server1 -->|Atomic Lua Eval| Redis[(Redis Server)]
    Server2 -->|Atomic Lua Eval| Redis
    
    classDef client fill:#3b82f6,stroke:#1d4ed8,stroke-width:2px,color:#fff;
    classDef server fill:#10b981,stroke:#047857,stroke-width:2px,color:#fff;
    classDef store fill:#ef4444,stroke:#b91c1c,stroke-width:2px,color:#fff;
    class Client,LoadTester client;
    class Server1,Server2 server;
    class Redis store;
```

---

## Algorithm Trade-offs & Comparisons

| Algorithm | In-Memory Memory Cost | Time Complexity | Distributed Race Condition Risk | Trade-off / Characteristic |
| :--- | :--- | :--- | :--- | :--- |
| **Token Bucket** | $O(1)$ per key | $O(1)$ | High (Mitigated via Redis Lua) | Smooth refill over time; allows burst traffic. |
| **Fixed Window** | $O(1)$ per key | $O(1)$ | High (Mitigated via Redis INCR) | Simplest implementation; suffers from traffic spikes at window boundaries. |
| **Sliding Window Log** | $O(N)$ (proportional to rate) | $O(\log N)$ | High (Mitigated via Redis ZSET) | Most accurate sliding limit; high memory usage under heavy request counts. |

---

## Quick Start (Docker Compose)

Run the entire distributed system (Redis, 3 replica rate-limiter nodes serving the dashboard) with one command:

```bash
docker-compose up --build
```

- **Limiter Node 1 (Token Bucket)**: Accessible on `http://localhost:8080` (Open in browser to see the dashboard!)
- **Limiter Node 2 (Fixed Window)**: Accessible on `http://localhost:8081` (Open in browser to see the dashboard!)
- **Limiter Node 3 (Sliding Window)**: Accessible on `http://localhost:8082` (Open in browser to see the dashboard!)

---

## Local Compilation & Development (Windows / MinGW)

### Prerequisite
Make sure you have `g++` installed.

### 1. Compile backend and test utilities
Run the following commands in the project root:

```bash
# Build the main API Server
g++ -std=gnu++11 -Iinternal -Ithird_party/std_override -Ithird_party -D_WIN32_WINNT=0x0A00 -DJSON_HAS_CPP_11 cmd/server/main.cpp internal/limiter/token_bucket.cpp internal/limiter/fixed_window.cpp internal/limiter/sliding_window.cpp internal/store/redis_client.cpp -o server.exe -lws2_32

# Build the Unit Test suite
g++ -std=gnu++11 -Iinternal -Ithird_party/std_override -Ithird_party -D_WIN32_WINNT=0x0A00 cmd/tests/main.cpp internal/limiter/token_bucket.cpp internal/limiter/fixed_window.cpp internal/limiter/sliding_window.cpp internal/store/redis_client.cpp -o test_runner.exe -lws2_32

# Build the Load Tester tool
g++ -std=gnu++11 -Iinternal -Ithird_party/std_override -Ithird_party -D_WIN32_WINNT=0x0A00 -DJSON_HAS_CPP_11 cmd/loadtest/main.cpp -o loadtest.exe -lws2_32
```

### 2. Run unit tests
```bash
.\test_runner.exe
```

### 3. Run the rate limiter server
Start in local memory mode:
```bash
# Runs Token Bucket by default on port 8080
.\server.exe --store=memory --algo=token_bucket --port=8080
```

Open `http://localhost:8080` in your web browser to immediately access the interactive console!

---

## Benchmark Results (Local Memory Mode)

Running our custom load tester with **10 concurrent threads** making **10,000 requests** against `server.exe` yields:

```text
=============================================
        C++ Load Tester Running...
Target       : http://127.0.0.1:8080/check
Algorithm    : token_bucket
Concurrency  : 10 threads
Total Req    : 10000 (1000 per thread)
=============================================

Results:
---------------------------------------------
Duration            : 0.94 seconds
Total Requests      : 10000
Allowed (200 OK)    : 10000
Blocked (429 Limit) : 0
Errors/Timeouts     : 0
Throughput (RPS)    : 10638.30 req/sec
---------------------------------------------
Average Latency     : 0.88 ms
p50 (Median)        : 0.80 ms
p95 Latency         : 1.40 ms
p99 Latency         : 2.10 ms
=============================================
```

*Note: Results were captured on Windows 10, Intel Core i7, under local loopback.*

---

## API Reference

### 1. Evaluate Rate Limit
Evaluates whether a request should be allowed or blocked.

- **URL**: `/check`
- **Method**: `POST`
- **Headers**: `Content-Type: application/json`
- **Payload**:
  ```json
  {
    "identifier": "user_api_key_abc",
    "limit": 100,
    "window": 60,
    "algorithm": "token_bucket"
  }
  ```

#### Response (Allowed - `200 OK`)
- **Headers**:
  ```text
  X-RateLimit-Limit: 100
  X-RateLimit-Remaining: 99
  X-RateLimit-Reset: 1782439200
  ```
- **Body**:
  ```json
  {
    "allowed": true,
    "remaining": 99,
    "retry_after": 0
  }
  ```

#### Response (Rate Limited - `429 Too Many Requests`)
- **Headers**:
  ```text
  X-RateLimit-Limit: 100
  X-RateLimit-Remaining: 0
  X-RateLimit-Reset: 1782439200
  Retry-After: 12
  ```
- **Body**:
  ```json
  {
    "allowed": false,
    "remaining": 0,
    "retry_after": 12
  }
  ```

### 2. Fetch Server Metrics
Retrieves server analytics for real-time telemetry.

- **URL**: `/metrics`
- **Method**: `GET`
- **Response (200 OK)**:
  ```json
  {
    "total_requests": 14758,
    "allowed": 10000,
    "rejected": 4758,
    "requests_per_sec": 10638.3
  }
  ```
