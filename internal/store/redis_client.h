#pragma once

#ifdef _WIN32
    #ifndef _WIN32_WINNT
        #define _WIN32_WINNT 0x0600
    #endif
    #include <winsock2.h>
    #include <ws2tcpip.h>
    typedef SOCKET socket_t;
#else
    #include <sys/types.h>
    #include <sys/socket.h>
    #include <netdb.h>
    #include <arpa/inet.h>
    #include <unistd.h>
    typedef int socket_t;
    #define INVALID_SOCKET -1
    #define closesocket close
#endif

#include <string>
#include <vector>
#include <memory>
#include <stdexcept>

enum class RedisType {
    SimpleString,
    Error,
    Integer,
    BulkString,
    Array,
    Nil
};

struct RedisValue {
    RedisType type = RedisType::Nil;
    std::string string_val;
    long long int_val = 0;
    std::vector<RedisValue> array_val;

    bool is_error() const { return type == RedisType::Error; }
    bool is_nil() const { return type == RedisType::Nil; }
};

class RedisClient {
public:
    RedisClient();
    ~RedisClient();

    bool Connect(const std::string& host, int port);
    void Disconnect();
    bool IsConnected() const;

    // Send a command (represented as a list of string arguments) and return the response value.
    RedisValue Execute(const std::vector<std::string>& args);

private:
    socket_t sock_;
    bool connected_;
    std::string host_;
    int port_;

    // Serialization helper
    std::string FormatRESP(const std::vector<std::string>& args);

    // Parsing helpers
    RedisValue ParseResponse(std::string& buffer, size_t& offset);
    std::string ReadLine(std::string& buffer, size_t& offset);
    bool FillBuffer(std::string& buffer);
};

