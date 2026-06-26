#include "token_bucket.h"
#include <cmath>
#include <algorithm>
#include <chrono>
#include <iostream>


// Lua script for Token Bucket in Redis
static const std::string tb_lua = R"(
local key = KEYS[1]
local limit = tonumber(ARGV[1])
local refill_rate = tonumber(ARGV[2])
local now = tonumber(ARGV[3])
local capacity = tonumber(ARGV[4])

local data = redis.call('HMGET', key, 'tokens', 'last_refill')
local tokens = tonumber(data[1])
local last_refill = tonumber(data[2])

if not tokens then
    tokens = capacity
    last_refill = now
else
    local elapsed = math.max(0, now - last_refill)
    tokens = math.min(capacity, tokens + (elapsed * refill_rate))
end

local allowed = 0
local remaining = 0
local retry_after = 0

if tokens >= 1 then
    tokens = tokens - 1
    allowed = 1
    remaining = math.floor(tokens)
    last_refill = now
else
    allowed = 0
    remaining = 0
    local missing = 1 - tokens
    retry_after = missing / refill_rate
end

redis.call('HMSET', key, 'tokens', tokens, 'last_refill', last_refill)
local ttl = math.ceil(capacity / refill_rate) * 2
redis.call('EXPIRE', key, ttl)

return {allowed, remaining, math.ceil(retry_after)}
)";

TokenBucketLimiter::TokenBucketLimiter(std::shared_ptr<RedisClient> redis_client)
    : redis_(redis_client) {}

LimitResult TokenBucketLimiter::Allow(const std::string& key, int limit, int window_sec) {
    if (redis_ && redis_->IsConnected()) {
        return AllowRedis(key, limit, window_sec);
    }
    return AllowMemory(key, limit, window_sec);
}

LimitResult TokenBucketLimiter::AllowMemory(const std::string& key, int limit, int window_sec) {
    std::shared_ptr<MemoryBucket> bucket;
    
    // Find or create bucket (using map lock)
    {
        std::lock_guard<std::mutex> lock(map_mu_);
        auto it = buckets_.find(key);
        if (it == buckets_.end()) {
            bucket = std::make_shared<MemoryBucket>();
            bucket->tokens = static_cast<double>(limit);
            bucket->last_refill = std::chrono::steady_clock::now();
            buckets_[key] = bucket;
        } else {
            bucket = it->second;
        }
    }

    // Process bucket operations (using specific bucket lock)
    std::lock_guard<std::mutex> lock(bucket->mu);
    
    auto now = std::chrono::steady_clock::now();
    double elapsed = std::chrono::duration<double>(now - bucket->last_refill).count();
    double refill_rate = static_cast<double>(limit) / static_cast<double>(window_sec);

    // Refill tokens
    bucket->tokens = std::min(static_cast<double>(limit), bucket->tokens + (elapsed * refill_rate));
    bucket->last_refill = now;

    LimitResult res;
    if (bucket->tokens >= 1.0) {
        bucket->tokens -= 1.0;
        res.allowed = true;
        res.remaining = static_cast<int>(std::floor(bucket->tokens));
        res.retry_after = std::chrono::seconds(0);
    } else {
        res.allowed = false;
        res.remaining = 0;
        double missing = 1.0 - bucket->tokens;
        double wait_sec = std::ceil(missing / refill_rate);
        res.retry_after = std::chrono::seconds(static_cast<int>(wait_sec));
    }

    return res;
}

LimitResult TokenBucketLimiter::AllowRedis(const std::string& key, int limit, int window_sec) {
    double refill_rate = static_cast<double>(limit) / static_cast<double>(window_sec);
    
    auto sys_now = std::chrono::system_clock::now();
    double now_sec = std::chrono::duration<double>(sys_now.time_since_epoch()).count();

    // Call Redis Eval
    RedisValue res = redis_->Execute({
        "EVAL",
        tb_lua,
        "1",
        "tb:" + key,
        std::to_string(limit),
        std::to_string(refill_rate),
        std::to_string(now_sec),
        std::to_string(limit)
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
        // Fallback: If Redis fails, log it and fail open (allow request)
        std::cerr << "Redis Error: " << res.string_val << std::endl;
    }

    return r;
}
