#pragma once

#include "limiter.h"
#include "store/redis_client.h"
#include <unordered_map>
#include <vector>
#include <mutex>
#include <memory>

class SlidingWindowLimiter : public Limiter {
public:
    SlidingWindowLimiter(std::shared_ptr<RedisClient> redis_client = nullptr);
    ~SlidingWindowLimiter() override = default;

    LimitResult Allow(const std::string& key, int limit, int window_sec) override;

private:
    struct MemoryLog {
        std::vector<std::chrono::steady_clock::time_point> timestamps;
        std::mutex mu;
    };

    std::shared_ptr<RedisClient> redis_;
    std::mutex map_mu_;
    std::unordered_map<std::string, std::shared_ptr<MemoryLog>> logs_;

    // To ensure unique members in Redis ZSET
    long long redis_unique_counter_ = 0;
    std::mutex counter_mu_;

    LimitResult AllowMemory(const std::string& key, int limit, int window_sec);
    LimitResult AllowRedis(const std::string& key, int limit, int window_sec);
};
