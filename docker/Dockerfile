# Build stage
FROM ubuntu:26.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    git \
    curl \
    unzip \
    libcurl4-openssl-dev \
    libssl-dev \
    ta-lib-dev \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

# Download pre-built DuckDB static library + source headers
WORKDIR /duckdb
RUN curl -fSL \
    https://github.com/duckdb/duckdb/releases/download/v1.5.5/static-libs-linux-amd64.zip \
    -o duckdb.zip \
    && unzip duckdb.zip \
    && rm duckdb.zip

# DuckDB C++ headers are only in the source tree, not in the static-libs zip
WORKDIR /duckdb-src
RUN curl -fSL \
    https://github.com/duckdb/duckdb/archive/refs/tags/v1.5.5.tar.gz \
    -o duckdb-src.tar.gz \
    && tar xzf duckdb-src.tar.gz \
    && rm duckdb-src.tar.gz

WORKDIR /build
COPY CMakeLists.txt .
COPY src/ src/
COPY config/ config/
RUN cmake -B build -DCMAKE_BUILD_TYPE=Release \
         -DDUCKDB_DIR=/duckdb \
         -DDUCKDB_SRC_DIR=/duckdb-src/duckdb-1.5.5 2>&1 \
    && cmake --build build --target featac -j$(nproc)

# Runtime stage
FROM ubuntu:26.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    libcurl4 \
    curl \
    ca-certificates \
    libta-lib0 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

COPY --from=builder /build/build/featac /usr/local/bin/featac
COPY config/default.json /app/config/default.json

EXPOSE 8080

HEALTHCHECK --interval=30s --timeout=5s --start-period=10s --retries=3 \
    CMD curl -f http://localhost:8080/health || exit 1

ENTRYPOINT ["featac"]
CMD ["serve", "--config", "/app/config/default.json"]
