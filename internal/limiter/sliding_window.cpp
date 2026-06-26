#include "sliding_window.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

static const std::string sw_lua = R"(
local key = KEYS[1]
local limit = tonumber(ARGV[1])
local window = tonumber(ARGV[2])
local now = tonumber(ARGV[3])
local unique_id = ARGV[4]

local clear_before = now - window
redis.call('ZREMRANGEBYSCORE', key, '-inf', clear_before)

local current = redis.call('ZCARD', key)

local allowed = 0
local remaining = 0
local retry_after = 0

if current < limit then
    redis.call('ZADD', key, now, unique_id)
    allowed = 1
    remaining = limit - current - 1
else
    remaining = 0
    local oldest = redis.call('ZRANGE', key, 0, 0, 'WITHSCORES')
    if oldest and oldest[2] then
        retry_after = tonumber(oldest[2]) + window - now
    else
        retry_after = window
    end
end

redis.call('EXPIRE', key, window + 2)
return {allowed, remaining, math.ceil(retry_after)}
)";

SlidingWindowLimiter::SlidingWindowLimiter(
    std::shared_ptr<RedisClient> redis_client)
    : redis_(redis_client) {}

LimitResult SlidingWindowLimiter::Allow(const std::string &key, int limit,
                                        int window_sec) {
  if (redis_ && redis_->IsConnected()) {
    return AllowRedis(key, limit, window_sec);
  }
  return AllowMemory(key, limit, window_sec);
}

LimitResult SlidingWindowLimiter::AllowMemory(const std::string &key, int limit,
                                              int window_sec) {
  auto now = std::chrono::steady_clock::now();
  auto cutoff = now - std::chrono::seconds(window_sec);

  std::shared_ptr<MemoryLog> log;
  {
    std::lock_guard<std::mutex> lock(map_mu_);
    auto it = logs_.find(key);
    if (it == logs_.end()) {
      log = std::make_shared<MemoryLog>();
      logs_[key] = log;
    } else {
      log = it->second;
    }
  }

  std::lock_guard<std::mutex> lock(log->mu);

  // Remove expired entries using lower_bound (since timestamps are sorted)
  auto it =
      std::lower_bound(log->timestamps.begin(), log->timestamps.end(), cutoff);
  if (it != log->timestamps.begin()) {
    log->timestamps.erase(log->timestamps.begin(), it);
  }

  LimitResult res;
  if (log->timestamps.size() < static_cast<size_t>(limit)) {
    log->timestamps.push_back(now);
    res.allowed = true;
    res.remaining = limit - static_cast<int>(log->timestamps.size());
    res.retry_after = std::chrono::seconds(0);
  } else {
    res.allowed = false;
    res.remaining = 0;

    auto oldest = log->timestamps.front();
    auto oldest_expire = oldest + std::chrono::seconds(window_sec);
    double wait_sec =
        std::chrono::duration<double>(oldest_expire - now).count();
    res.retry_after = std::chrono::seconds(
        static_cast<int>(std::max(1.0, std::ceil(wait_sec))));
  }

  return res;
}

LimitResult SlidingWindowLimiter::AllowRedis(const std::string &key, int limit,
                                             int window_sec) {
  auto sys_now = std::chrono::system_clock::now();
  double now_sec =
      std::chrono::duration<double>(sys_now.time_since_epoch()).count();

  std::string unique_member;
  {
    std::lock_guard<std::mutex> lock(counter_mu_);
    redis_unique_counter_++;
    unique_member =
        std::to_string(now_sec) + "_" + std::to_string(redis_unique_counter_);
  }

  RedisValue res = redis_->Execute(
      {"EVAL", sw_lua, "1", "sw:" + key, std::to_string(limit),
       std::to_string(window_sec), std::to_string(now_sec), unique_member});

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
