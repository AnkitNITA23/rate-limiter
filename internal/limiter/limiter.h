#pragma once

#include <string>
#include <chrono>

struct LimitResult {
    bool allowed;
    int remaining;
    std::chrono::seconds retry_after;
};

class Limiter {
public:
    virtual ~Limiter() = default;
    
    virtual LimitResult Allow(const std::string& key, int limit, int window_sec) = 0;
};


