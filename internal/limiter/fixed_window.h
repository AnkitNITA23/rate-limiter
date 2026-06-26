#pragma once

#include "limiter.h"
#include "store/redis_client.h"
#include <unordered_map>
#include <mutex>
#include <memory>

class FixedWindowLimiter : public Limiter {
public:
    FixedWindowLimiter(std::shared_ptr<RedisClient> redis_client = nullptr);
    ~FixedWindowLimiter() override = default;

    LimitResult Allow(const std::string& key, int limit, int window_sec) override;

private:
    struct MemoryWindow {
        long long window_id;
        int count;
        std::mutex mu;
    };

    std::shared_ptr<RedisClient> redis_;
    std::mutex map_mu_;
    std::unordered_map<std::string, std::shared_ptr<MemoryWindow>> windows_;

    LimitResult AllowMemory(const std::string& key, int limit, int window_sec);
    LimitResult AllowRedis(const std::string& key, int limit, int window_sec);
};
