package limiter

import (
	"time"
)

// Limiter defines the interface for all rate limiting algorithms.
type Limiter interface {
	// Allow checks if a request is allowed for the given key, limit, and window.
	// It returns:
	// - allowed: true if the request is within the limit
	// - remaining: remaining allowed requests/tokens
	// - retryAfter: how long to wait before retrying (0 if allowed)
	Allow(key string, limit int, windowSec int) (allowed bool, remaining int, retryAfter time.Duration)
}

// Algorithm names as constants
const (
	AlgoTokenBucket   = "token_bucket"
	AlgoFixedWindow   = "fixed_window"
	AlgoSlidingWindow = "sliding_window"
)
