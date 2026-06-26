#include "redis_client.h"
#include <iostream>
#include <sstream>


RedisClient::RedisClient() : sock_(INVALID_SOCKET), connected_(false), port_(0) {
#ifdef _WIN32
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif
}

RedisClient::~RedisClient() {
    Disconnect();
#ifdef _WIN32
    WSACleanup();
#endif
}

bool RedisClient::Connect(const std::string& host, int port) {
    if (connected_) {
        Disconnect();
    }

    host_ = host;
    port_ = port;

    struct addrinfo hints = {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* result = nullptr;
    std::string port_str = std::to_string(port);
    if (getaddrinfo(host.c_str(), port_str.c_str(), &hints, &result) != 0) {
        return false;
    }

    sock_ = socket(result->ai_family, result->ai_socktype, result->ai_protocol);
    if (sock_ == INVALID_SOCKET) {
        freeaddrinfo(result);
        return false;
    }

    if (connect(sock_, result->ai_addr, (int)result->ai_addrlen) == INVALID_SOCKET) {
        closesocket(sock_);
        sock_ = INVALID_SOCKET;
        freeaddrinfo(result);
        return false;
    }

    freeaddrinfo(result);
    connected_ = true;
    return true;
}

void RedisClient::Disconnect() {
    if (connected_) {
        closesocket(sock_);
        sock_ = INVALID_SOCKET;
        connected_ = false;
    }
}

bool RedisClient::IsConnected() const {
    return connected_;
}

std::string RedisClient::FormatRESP(const std::vector<std::string>& args) {
    std::string resp = "*" + std::to_string(args.size()) + "\r\n";
    for (const auto& arg : args) {
        resp += "$" + std::to_string(arg.size()) + "\r\n" + arg + "\r\n";
    }
    return resp;
}

RedisValue RedisClient::Execute(const std::vector<std::string>& args) {
    if (!connected_) {
        // Try to auto-reconnect if host/port is set
        if (!host_.empty() && port_ != 0) {
            Connect(host_, port_);
        }
        if (!connected_) {
            RedisValue err;
            err.type = RedisType::Error;
            err.string_val = "Not connected to Redis";
            return err;
        }
    }

    std::string query = FormatRESP(args);
    int sent = send(sock_, query.c_str(), (int)query.size(), 0);
    if (sent == INVALID_SOCKET) {
        Disconnect();
        RedisValue err;
        err.type = RedisType::Error;
        err.string_val = "Failed to send command to Redis";
        return err;
    }

    std::string buffer;
    size_t offset = 0;
    
    // Read and parse until we get a full value
    while (true) {
        if (offset >= buffer.size()) {
            buffer.clear();
            offset = 0;
            if (!FillBuffer(buffer)) {
                Disconnect();
                RedisValue err;
                err.type = RedisType::Error;
                err.string_val = "Disconnected during read";
                return err;
            }
        }

        try {
            return ParseResponse(buffer, offset);
        } catch (const std::underflow_error&) {
            // Need more data in buffer, read again
            if (!FillBuffer(buffer)) {
                Disconnect();
                RedisValue err;
                err.type = RedisType::Error;
                err.string_val = "Disconnected during retry read";
                return err;
            }
        } catch (const std::exception& e) {
            RedisValue err;
            err.type = RedisType::Error;
            err.string_val = e.what();
            return err;
        }
    }
}

bool RedisClient::FillBuffer(std::string& buffer) {
    char buf[8192];
    int n = recv(sock_, buf, sizeof(buf), 0);
    if (n <= 0) {
        return false;
    }
    buffer.append(buf, n);
    return true;
}

std::string RedisClient::ReadLine(std::string& buffer, size_t& offset) {
    size_t pos = buffer.find("\r\n", offset);
    if (pos == std::string::npos) {
        throw std::underflow_error("Need more data");
    }
    std::string line = buffer.substr(offset, pos - offset);
    offset = pos + 2; // skip \r\n
    return line;
}

RedisValue RedisClient::ParseResponse(std::string& buffer, size_t& offset) {
    if (offset >= buffer.size()) {
        throw std::underflow_error("Need more data");
    }

    char prefix = buffer[offset];
    offset++;

    RedisValue val;
    if (prefix == '+') {
        val.type = RedisType::SimpleString;
        val.string_val = ReadLine(buffer, offset);
        return val;
    } else if (prefix == '-') {
        val.type = RedisType::Error;
        val.string_val = ReadLine(buffer, offset);
        return val;
    } else if (prefix == ':') {
        val.type = RedisType::Integer;
        val.int_val = std::stoll(ReadLine(buffer, offset));
        return val;
    } else if (prefix == '$') {
        std::string len_str = ReadLine(buffer, offset);
        long long len = std::stoll(len_str);
        if (len == -1) {
            val.type = RedisType::Nil;
            return val;
        }
        
        // Wait until we have len + 2 bytes (the string plus \r\n)
        while (buffer.size() - offset < static_cast<size_t>(len + 2)) {
            if (!FillBuffer(buffer)) {
                throw std::runtime_error("Disconnected while reading bulk string");
            }
        }
        
        val.type = RedisType::BulkString;
        val.string_val = buffer.substr(offset, len);
        offset += len + 2; // skip value plus \r\n
        return val;
    } else if (prefix == '*') {
        std::string count_str = ReadLine(buffer, offset);
        long long count = std::stoll(count_str);
        if (count == -1) {
            val.type = RedisType::Nil;
            return val;
        }
        
        val.type = RedisType::Array;
        val.array_val.reserve(count);
        for (long long i = 0; i < count; ++i) {
            val.array_val.push_back(ParseResponse(buffer, offset));
        }
        return val;
    } else {
        throw std::runtime_error(std::string("Unknown RESP prefix: ") + prefix);
    }
}
