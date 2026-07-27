cmake_minimum_required(VERSION 3.16)
project(featac VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(CURL REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

include(FetchContent)

FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.18.3
)
FetchContent_Declare(
    json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
)
FetchContent_MakeAvailable(httplib json)

# DuckDB: use pre-built static library from GitHub releases.
# Set DUCKDB_DIR to the extracted static-libs zip dir (containing libduckdb_static.a).
# Set DUCKDB_SRC_DIR to the DuckDB source tree root (containing src/include/).
set(DUCKDB_DIR "" CACHE PATH "Path to pre-built DuckDB libs (static-libs zip)")
set(DUCKDB_SRC_DIR "" CACHE PATH "Path to DuckDB source tree (for C++ headers)")
if(DUCKDB_DIR)
    set(DUCKDB_INCLUDE_DIR ${DUCKDB_SRC_DIR}/src/include)
    set(DUCKDB_LIBRARY ${DUCKDB_DIR}/libduckdb_static.a)
    if(NOT EXISTS ${DUCKDB_LIBRARY})
        message(FATAL_ERROR "DuckDB static library not found at ${DUCKDB_LIBRARY}")
    endif()
    if(NOT EXISTS ${DUCKDB_INCLUDE_DIR}/duckdb.hpp)
        message(FATAL_ERROR "DuckDB header duckdb.hpp not found at ${DUCKDB_INCLUDE_DIR}")
    endif()
    message(STATUS "Using pre-built DuckDB from ${DUCKDB_DIR} with headers from ${DUCKDB_SRC_DIR}")
endif()

# Without DUCKDB_DIR, try FetchContent as fallback for local development
if(NOT DUCKDB_DIR)
    FetchContent_Declare(
        duckdb
        GIT_REPOSITORY https://github.com/duckdb/duckdb.git
        GIT_TAG v1.5.5
        GIT_SHALLOW TRUE
    )
    set(BUILD_SHELL OFF CACHE BOOL "" FORCE)
    set(BUILD_UNITTESTS OFF CACHE BOOL "" FORCE)
    set(ENABLE_EXTENSION_AUTOLOADING OFF CACHE BOOL "" FORCE)
    set(ENABLE_EXTENSION_AUTOINSTALL OFF CACHE BOOL "" FORCE)
    set(BUILD_BENCHMARK OFF CACHE BOOL "" FORCE)
    set(BUILD_TPCH OFF CACHE BOOL "" FORCE)
    set(BUILD_JEMALLOC OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(duckdb)
endif()

add_executable(featac
    src/main.cpp
    src/api/server.cpp
    src/cache/duckdb_manager.cpp
    src/backtest/engine.cpp
    src/backtest/portfolio.cpp
    src/backtest/predictor.cpp
    src/backtest/strategy.cpp
    src/backtest/performance.cpp
    src/fetcher/alpaca_client.cpp
    src/fetcher/yahoo_client.cpp
    src/indicators/calculator.cpp
    src/cli/cli.cpp
    src/service/indicator_service.cpp
    src/models/types.cpp
    src/util/config.cpp
    src/util/logging.cpp
    src/util/duckdb_ext_stub.cpp
)

find_path(TA_LIB_INCLUDE_DIR ta-lib/ta_libc.h)
find_library(TA_LIB_LIBRARY ta-lib)

# DuckDB include path (from FetchContent or pre-built)
if(duckdb_SOURCE_DIR)
    set(DUCKDB_INCLUDE_DIR ${duckdb_SOURCE_DIR}/src/include)
endif()

target_include_directories(featac PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${httplib_SOURCE_DIR}
    ${TA_LIB_INCLUDE_DIR}
    ${DUCKDB_INCLUDE_DIR}
)

if(DUCKDB_LIBRARY)
    # Pre-built DuckDB: use --whole-archive to force all symbols in,
    # then link system libs DuckDB depends on.
    target_link_options(featac BEFORE PRIVATE
        -Wl,--whole-archive "${DUCKDB_LIBRARY}"
        -Wl,--no-whole-archive
    )
    target_link_libraries(featac PRIVATE
        nlohmann_json::nlohmann_json
        CURL::libcurl
        Threads::Threads
        ${TA_LIB_LIBRARY}
        pthread dl
    )
    find_package(OpenSSL REQUIRED)
    target_link_libraries(featac PRIVATE OpenSSL::SSL OpenSSL::Crypto)
else()
    # DuckDB from FetchContent: use the cmake target directly
    target_link_libraries(featac PRIVATE
        duckdb_static
        nlohmann_json::nlohmann_json
        CURL::libcurl
        Threads::Threads
        ${TA_LIB_LIBRARY}
        OpenSSL::SSL OpenSSL::Crypto
    )
endif()

install(TARGETS featac RUNTIME DESTINATION bin)
install(DIRECTORY config/ DESTINATION etc/featac)
