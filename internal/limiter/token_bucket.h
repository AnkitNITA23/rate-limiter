#pragma once

#include "limiter.h"
#include "store/redis_client.h"
#include <unordered_map>
#include <mutex>
#include <memory>

class TokenBucketLimiter : public Limiter {
public:
    // If redis_client is null, TokenBucketLimiter runs in memory.
    TokenBucketLimiter(std::shared_ptr<RedisClient> redis_client = nullptr);
    ~TokenBucketLimiter() override = default;

    LimitResult Allow(const std::string& key, int limit, int window_sec) override;

private:
    struct MemoryBucket {
        double tokens;
        std::chrono::steady_clock::time_point last_refill;
        std::mutex mu;
    };

    std::shared_ptr<RedisClient> redis_;
    
    // In-memory bucket storage
    std::mutex map_mu_;
    std::unordered_map<std::string, std::shared_ptr<MemoryBucket>> buckets_;

    LimitResult AllowMemory(const std::string& key, int limit, int window_sec);
    LimitResult AllowRedis(const std::string& key, int limit, int window_sec);
};
