#include <mutex>
#include <iostream>
#include <cassert>
#include <thread>
#include <chrono>

#include "limiter/limiter.h"
#include "limiter/token_bucket.h"
#include "limiter/fixed_window.h"
#include "limiter/sliding_window.h"

void test_token_bucket() {
    std::cout << "Testing Token Bucket..." << std::endl;
    TokenBucketLimiter lim(nullptr); // Memory mode
    
    // Allow 5 requests in a 10s window
    for (int i = 0; i < 5; ++i) {
        LimitResult r = lim.Allow("user_tb", 5, 10);
        assert(r.allowed == true);
        assert(r.remaining == 4 - i);
    }
    
    // 6th should be blocked
    LimitResult r = lim.Allow("user_tb", 5, 10);
    assert(r.allowed == false);
    assert(r.remaining == 0);
    assert(r.retry_after.count() > 0);
    
    // Wait for 2 seconds (refills some tokens)
    std::this_thread::sleep_for(std::chrono::milliseconds(2100));
    LimitResult r2 = lim.Allow("user_tb", 5, 10);
    // Refill rate is 5 tokens / 10 sec = 0.5 tokens/sec. 2.1 seconds gives ~1 token.
    assert(r2.allowed == true);
    
    std::cout << "Token Bucket Passed!" << std::endl;
}

void test_fixed_window() {
    std::cout << "Testing Fixed Window..." << std::endl;
    FixedWindowLimiter lim(nullptr);
    
    for (int i = 0; i < 5; ++i) {
        LimitResult r = lim.Allow("user_fw", 5, 10);
        assert(r.allowed == true);
        assert(r.remaining == 4 - i);
    }
    
    LimitResult r = lim.Allow("user_fw", 5, 10);
    assert(r.allowed == false);
    assert(r.remaining == 0);
    assert(r.retry_after.count() > 0);
    
    std::cout << "Fixed Window Passed!" << std::endl;
}

void test_sliding_window() {
    std::cout << "Testing Sliding Window..." << std::endl;
    SlidingWindowLimiter lim(nullptr);
    
    for (int i = 0; i < 5; ++i) {
        LimitResult r = lim.Allow("user_sw", 5, 10);
        assert(r.allowed == true);
        assert(r.remaining == 4 - i);
    }
    
    LimitResult r = lim.Allow("user_sw", 5, 10);
    assert(r.allowed == false);
    assert(r.remaining == 0);
    assert(r.retry_after.count() > 0);
    
    std::cout << "Sliding Window Passed!" << std::endl;
}

int main() {
    test_token_bucket();
    test_fixed_window();
    test_sliding_window();
    std::cout << "All C++ rate-limiter unit tests passed successfully!" << std::endl;
    return 0;
}
