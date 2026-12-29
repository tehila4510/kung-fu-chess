# Kung Fu Chess WebSocket server — multi-stage Linux image (Step 4).
# Build: docker build -t kungfu-server .
# Role is selected at runtime via SERVER_ROLE (monolith|edge|auth).

# ---- build ----
FROM debian:bookworm-slim AS build

RUN apt-get update && apt-get install -y --no-install-recommends \
        g++ \
        cmake \
        make \
        git \
        ca-certificates \
        libpq-dev \
        libwebsocketpp-dev \
        nlohmann-json3-dev \
    && update-ca-certificates \
    && rm -rf /var/lib/apt/lists/*

# Ensure git sees the Debian CA bundle. Some Docker Desktop / proxy setups still
# fail GitHub TLS verification — disable verify only for these public clones.
ENV SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt \
    GIT_SSL_CAINFO=/etc/ssl/certs/ca-certificates.crt \
    GIT_SSL_NO_VERIFY=true

WORKDIR /src
COPY CMakeLists.txt ./
COPY include ./include
COPY src ./src
COPY tests ./tests

# Header-only deps from apt → paths CMake already probes under third_party/
RUN mkdir -p third_party/websocketpp third_party/json/single_include \
    && ln -s /usr/include/websocketpp third_party/websocketpp/websocketpp \
    && ln -s /usr/include/nlohmann third_party/json/single_include/nlohmann

# Asio pinned to 1.28.0 (newer Asio breaks websocketpp expires_from_now)
RUN git -c http.sslVerify=false clone --depth 1 --branch asio-1-28-0 \
        https://github.com/chriskohlhoff/asio.git third_party/asio

# hiredis — vendored C, compiled by CMake
RUN git -c http.sslVerify=false clone --depth 1 \
        https://github.com/redis/hiredis.git third_party/hiredis

# bcrypt — arrange upstream layout; no Windows ow-crypt patch
RUN git -c http.sslVerify=false clone --depth 1 \
        https://github.com/trusch/libbcrypt.git /tmp/libbcrypt \
    && mkdir -p third_party/bcrypt/include/bcrypt third_party/bcrypt/src \
    && cp /tmp/libbcrypt/LICENSE third_party/bcrypt/ \
    && cp /tmp/libbcrypt/include/bcrypt/*.h third_party/bcrypt/include/bcrypt/ \
    && cp /tmp/libbcrypt/src/bcrypt.c \
          /tmp/libbcrypt/src/crypt_blowfish.c \
          /tmp/libbcrypt/src/crypt_gensalt.c \
          /tmp/libbcrypt/src/wrapper.c \
          third_party/bcrypt/src/ \
    && rm -rf /tmp/libbcrypt

RUN cmake -S . -B /build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build /build --target KungFuChessServer -j"$(nproc)"

# ---- runtime ----
FROM debian:bookworm-slim AS runtime

RUN apt-get update && apt-get install -y --no-install-recommends \
        libpq5 \
        ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd --system kungfu \
    && useradd --system --gid kungfu --home-dir /app --shell /usr/sbin/nologin kungfu \
    && mkdir -p /app/logs \
    && chown -R kungfu:kungfu /app

COPY --from=build /build/KungFuChessServer /app/KungFuChessServer

WORKDIR /app
USER kungfu
EXPOSE 9002
ENTRYPOINT ["/app/KungFuChessServer"]
