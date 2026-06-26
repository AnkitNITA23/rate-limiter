#pragma once

#ifdef _WIN32
    #define WIN32_LEAN_AND_MEAN
    #ifndef _WIN32_WINNT
        #define _WIN32_WINNT 0x0A00
    #endif
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <windows.h>
    
    // Explicitly declare WSAPoll, pollfd and Winsock2 structures for MinGW.org
    #if defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR)
        #ifndef POLLIN
            #define POLLIN      0x0100
            #define POLLPRI     0x0200
            #define POLLOUT     0x0010
            #define POLLERR     0x0001
            #define POLLHUP     0x0002
            #define POLLNVAL    0x0004
            
            struct pollfd {
                SOCKET fd;
                short events;
                short revents;
            };
            typedef unsigned long nfds_t;
        #endif

        extern "C" {
            int WSAAPI WSAPoll(struct pollfd* fdArray, ULONG fds, INT timeout);
            int WSAAPI inet_pton(int Family, const char *pszAddrString, void *pAddrBuf);
            const char* WSAAPI inet_ntop(int Family, const void *pAddrBuf, char *pStringBuf, size_t StringBufSize);
        }
    #endif

    // Windows Vista+ Condition Variable definitions if missing
    #ifndef CONDITION_VARIABLE_INIT
        #define CONDITION_VARIABLE_INIT {0}
    #endif
    #ifndef CONDITION_VARIABLE_LOCKMODE_SHARED
        #define CONDITION_VARIABLE_LOCKMODE_SHARED 0x1
    #endif

    // IPV6 options if missing
    #ifndef IPV6_V6ONLY
        #define IPV6_V6ONLY 27
    #endif

    // UWP file mapping shims for MinGW.org
    #if defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR)
        inline HANDLE CreateFile2(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, DWORD dwCreationDisposition, void* pCreateExParams) {
            return CreateFileW(lpFileName, dwDesiredAccess, dwShareMode, NULL, dwCreationDisposition, FILE_ATTRIBUTE_NORMAL, NULL);
        }
        inline HANDLE CreateFileMappingFromApp(HANDLE hFile, LPSECURITY_ATTRIBUTES lpFileMappingAttributes, ULONG flProtect, ULONG64 MaximumSize, LPCWSTR lpName) {
            return CreateFileMappingW(hFile, lpFileMappingAttributes, flProtect, MaximumSize >> 32, MaximumSize & 0xFFFFFFFF, lpName);
        }
        inline LPVOID MapViewOfFileFromApp(HANDLE hFileMappingObject, ULONG DesiredAccess, ULONG64 FileOffset, SIZE_T NumberOfBytesToMap) {
            return MapViewOfFile(hFileMappingObject, DesiredAccess, FileOffset >> 32, FileOffset & 0xFFFFFFFF, NumberOfBytesToMap);
        }
    #endif
#endif

#include <ctime>

// gmtime_s and _mkgmtime compatibility shims for MinGW.org
#ifdef _WIN32
    #if defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR)
        inline int gmtime_s(struct tm* _tm, const time_t* _time) {
            struct tm* t = std::gmtime(_time);
            if (!t) return 1;
            *_tm = *t;
            return 0;
        }
        extern "C" {
            time_t _mkgmtime(struct tm* timeptr);
        }
    #endif
#endif

// Define standard tags and lock templates missing from MinGW's <mutex>
namespace std {
    struct adopt_lock_t { explicit adopt_lock_t() = default; };
    struct defer_lock_t { explicit defer_lock_t() = default; };
    struct try_to_lock_t { explicit try_to_lock_t() = default; };

    #if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
        // Only declare these if they are not already defined
        constexpr adopt_lock_t adopt_lock{};
        constexpr defer_lock_t defer_lock{};
        constexpr try_to_lock_t try_to_lock{};
    #endif

    template <typename Mutex>
    class lock_guard {
    public:
        explicit lock_guard(Mutex& m) : m_(m) { m_.lock(); }
        ~lock_guard() { m_.unlock(); }
        lock_guard(const lock_guard&) = delete;
        lock_guard& operator=(const lock_guard&) = delete;
    private:
        Mutex& m_;
    };

    template <typename Mutex>
    class unique_lock {
    public:
        unique_lock() : m_(nullptr), owns_(false) {}
        explicit unique_lock(Mutex& m) : m_(&m), owns_(true) { m_->lock(); }
        unique_lock(Mutex& m, adopt_lock_t) : m_(&m), owns_(true) {} // adopt lock does not lock it
        ~unique_lock() { if (owns_ && m_) m_->unlock(); }
        
        // Move constructor
        unique_lock(unique_lock&& other) noexcept : m_(other.m_), owns_(other.owns_) {
            other.m_ = nullptr;
            other.owns_ = false;
        }
        
        // Move assignment
        unique_lock& operator=(unique_lock&& other) noexcept {
            if (this != &other) {
                if (owns_ && m_) m_->unlock();
                m_ = other.m_;
                owns_ = other.owns_;
                other.m_ = nullptr;
                other.owns_ = false;
            }
            return *this;
        }

        unique_lock(const unique_lock&) = delete;
        unique_lock& operator=(const unique_lock&) = delete;
        
        void lock() { if (m_) { m_->lock(); owns_ = true; } }
        void unlock() { if (m_ && owns_) { m_->unlock(); owns_ = false; } }
        
        Mutex* release() {
            Mutex* ret = m_;
            m_ = nullptr;
            owns_ = false;
            return ret;
        }
        
        bool owns_lock() const { return owns_; }
        Mutex* mutex() const { return m_; }
    private:
        Mutex* m_;
        bool owns_;
    };
}

// We include mingw.shared_mutex.h to define shared_lock and shared_mutex natively
// #include "../mingw.shared_mutex.h"
