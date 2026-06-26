# Build Stage
FROM alpine:3.18 AS builder
RUN apk add --no-cache g++ make cmake
WORKDIR /build

# Copy all source files
COPY cmd/ cmd/
COPY internal/ internal/
COPY third_party/ third_party/

# Compile the C++ server natively for Linux
RUN g++ -std=c++11 -O3 \
    cmd/server/main.cpp \
    internal/limiter/token_bucket.cpp \
    internal/limiter/fixed_window.cpp \
    internal/limiter/sliding_window.cpp \
    internal/store/redis_client.cpp \
    -Iinternal -Ithird_party -lpthread \
    -o server_bin

# Runtime Stage
FROM alpine:3.18
RUN apk add --no-cache libstdc++ libgcc
WORKDIR /app
COPY --from=builder /build/server_bin ./server

EXPOSE 8080
ENTRYPOINT ["./server"]
