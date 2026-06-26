#include "fixed_window.h"
#include <cmath>
#include <chrono>
#include <iostream>

// Lua script for Fixed Window in Redis
static const std::string fw_lua = R"(
local key = KEYS[1]
local limit = tonumber(ARGV[1])
local window = tonumber(ARGV[2])
local now = tonumber(ARGV[3])

local window_id = math.floor(now / window)
local window_key = key .. ":" .. window_id

local current = redis.call('INCR', window_key)
if current == 1 then
    redis.call('EXPIRE', window_key, window + 2)
end

local allowed = 0
local remaining = limit - current
local retry_after = 0

if current <= limit then
    allowed = 1
else
    remaining = 0
    retry_after = (window_id + 1) * window - now
end

return {allowed, remaining, math.ceil(retry_after)}
)";

FixedWindowLimiter::FixedWindowLimiter(std::shared_ptr<RedisClient> redis_client)
    : redis_(redis_client) {}

LimitResult FixedWindowLimiter::Allow(const std::string& key, int limit, int window_sec) {
    if (redis_ && redis_->IsConnected()) {
        return AllowRedis(key, limit, window_sec);
    }
    return AllowMemory(key, limit, window_sec);
}

LimitResult FixedWindowLimiter::AllowMemory(const std::string& key, int limit, int window_sec) {
    auto now_sec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();

    long long current_window = now_sec / window_sec;

    std::shared_ptr<MemoryWindow> window;
    {
        std::lock_guard<std::mutex> lock(map_mu_);
        auto it = windows_.find(key);
        if (it == windows_.end()) {
            window = std::make_shared<MemoryWindow>();
            window->window_id = current_window;
            window->count = 0;
            windows_[key] = window;
        } else {
            window = it->second;
        }
    }

    std::lock_guard<std::mutex> lock(window->mu);
    if (window->window_id != current_window) {
        window->window_id = current_window;
        window->count = 0;
    }

    window->count++;

    LimitResult res;
    if (window->count <= limit) {
        res.allowed = true;
        res.remaining = limit - window->count;
        res.retry_after = std::chrono::seconds(0);
    } else {
        res.allowed = false;
        res.remaining = 0;
        long long next_window_start = (current_window + 1) * window_sec;
        res.retry_after = std::chrono::seconds(next_window_start - now_sec);
    }

    return res;
}

LimitResult FixedWindowLimiter::AllowRedis(const std::string& key, int limit, int window_sec) {
    auto sys_now = std::chrono::system_clock::now();
    double now_sec = std::chrono::duration<double>(sys_now.time_since_epoch()).count();

    RedisValue res = redis_->Execute({
        "EVAL",
        fw_lua,
        "1",
        "fw:" + key,
        std::to_string(limit),
        std::to_string(window_sec),
        std::to_string(now_sec)
    });

    LimitResult r;
    r.allowed = true;
    r.remaining = limit - 1;
    r.retry_after = std::chrono::seconds(0);

    if (res.type == RedisType::Array && res.array_val.size() >= 3) {
        r.allowed = (res.array_val[0].int_val == 1);
        r.remaining = static_cast<int>(res.array_val[1].int_val);
        r.retry_after = std::chrono::seconds(res.array_val[2].int_val);
    } else if (res.is_error()) {
        std::cerr << "Redis Error: " << res.string_val << std::endl;
    }

    return r;
}


