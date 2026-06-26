package limiter

import (
	"context"
	"math"
	"sync"
	"time"

	"github.com/redis/go-redis/v9"
)

// tokenBucketLuaScript contains the Lua script for atomic Token Bucket execution in Redis.
const tokenBucketLuaScript = `
local key = KEYS[1]
local limit = tonumber(ARGV[1])         -- capacity
local refill_rate = tonumber(ARGV[2])   -- tokens per second
local now = tonumber(ARGV[3])           -- current unix timestamp (seconds with fraction)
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
`

type memoryBucket struct {
	tokens     float64
	lastRefill time.Time
	mu         sync.Mutex
}

type TokenBucketLimiter struct {
	rdb *redis.Client

	// In-memory storage fields
	mu      sync.RWMutex
	buckets map[string]*memoryBucket
}

func NewTokenBucketLimiter(rdb *redis.Client) *TokenBucketLimiter {
	lim := &TokenBucketLimiter{
		rdb:     rdb,
		buckets: make(map[string]*memoryBucket),
	}
	// Start a cleanup goroutine for in-memory buckets to prevent memory leaks
	if rdb == nil {
		go lim.cleanupLoop()
	}
	return lim
}

func (l *TokenBucketLimiter) Allow(key string, limit int, windowSec int) (bool, int, time.Duration) {
	if l.rdb != nil {
		return l.allowRedis(key, limit, windowSec)
	}
	return l.allowMemory(key, limit, windowSec)
}

func (l *TokenBucketLimiter) allowMemory(key string, limit int, windowSec int) (bool, int, time.Duration) {
	l.mu.Lock()
	bucket, exists := l.buckets[key]
	if !exists {
		bucket = &memoryBucket{
			tokens:     float64(limit),
			lastRefill: time.Now(),
		}
		l.buckets[key] = bucket
	}
	l.mu.Unlock()

	bucket.mu.Lock()
	defer bucket.mu.Unlock()

	now := time.Now()
	elapsed := now.Sub(bucket.lastRefill).Seconds()
	refillRate := float64(limit) / float64(windowSec)

	// Refill tokens
	bucket.tokens = math.Min(float64(limit), bucket.tokens+(elapsed*refillRate))
	bucket.lastRefill = now

	if bucket.tokens >= 1 {
		bucket.tokens--
		remaining := int(math.Floor(bucket.tokens))
		return true, remaining, 0
	}

	// Calculate wait time
	missing := 1.0 - bucket.tokens
	retryAfterSec := missing / refillRate
	retryAfter := time.Duration(math.Ceil(retryAfterSec)) * time.Second

	return false, 0, retryAfter
}

func (l *TokenBucketLimiter) allowRedis(key string, limit int, windowSec int) (bool, int, time.Duration) {
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()

	refillRate := float64(limit) / float64(windowSec)
	now := float64(time.Now().UnixNano()) / 1e9

	// Run Lua script
	res, err := l.rdb.Eval(ctx, tokenBucketLuaScript, []string{"tb:" + key}, limit, refillRate, now, limit).Result()
	if err != nil {
		// Fallback to allowing request in case of Redis failure
		return true, limit - 1, 0
	}

	results, ok := res.([]interface{})
	if !ok || len(results) < 3 {
		return true, limit - 1, 0
	}

	allowed := results[0].(int64) == 1
	remaining := int(results[1].(int64))
	retryAfterSec := results[2].(int64)

	var retryAfter time.Duration
	if retryAfterSec > 0 {
		retryAfter = time.Duration(retryAfterSec) * time.Second
	}

	return allowed, remaining, retryAfter
}

// cleanupLoop periodically sweeps stale in-memory buckets to free up memory.
func (l *TokenBucketLimiter) cleanupLoop() {
	ticker := time.NewTicker(30 * time.Second)
	for range ticker.C {
		l.mu.Lock()
		now := time.Now()
		for k, b := range l.buckets {
			b.mu.Lock()
			// If bucket is fully refilled and hasn't been accessed for a while, delete it
			if b.tokens >= b.tokens && now.Sub(b.lastRefill) > 5*time.Minute {
				delete(l.buckets, k)
			}
			b.mu.Unlock()
		}
		l.mu.Unlock()
	}
}
