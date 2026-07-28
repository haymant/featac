cmake_minimum_required(VERSION 3.18)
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
# When neither is set, we download pre-built binaries automatically.
set(DUCKDB_DIR "" CACHE PATH "Path to pre-built DuckDB libs (static-libs zip)")
set(DUCKDB_SRC_DIR "" CACHE PATH "Path to DuckDB source tree (for C++ headers)")

if(DUCKDB_DIR AND DUCKDB_SRC_DIR)
    # User provided both paths directly.
elseif(NOT DUCKDB_DIR AND NOT DUCKDB_SRC_DIR)
    # Auto-download pre-built DuckDB static library and source headers.
    set(_duckdb_version "v1.5.5")
    set(_duckdb_binary_url "https://github.com/duckdb/duckdb/releases/download/${_duckdb_version}/static-libs-linux-amd64.zip")
    set(_duckdb_source_url "https://github.com/duckdb/duckdb/archive/refs/tags/${_duckdb_version}.tar.gz")

    set(_duckdb_binary_dir "${CMAKE_BINARY_DIR}/_deps/duckdb-bin")
    set(_duckdb_source_dir "${CMAKE_BINARY_DIR}/_deps/duckdb-src")

    # Download and extract static library
    if(NOT EXISTS "${_duckdb_binary_dir}/libduckdb_static.a")
        message(STATUS "Downloading DuckDB pre-built static library from ${_duckdb_binary_url}")
        file(DOWNLOAD "${_duckdb_binary_url}"
             "${_duckdb_binary_dir}/duckdb.zip"
             SHOW_PROGRESS)
        file(ARCHIVE_EXTRACT INPUT "${_duckdb_binary_dir}/duckdb.zip"
             DESTINATION "${_duckdb_binary_dir}")
        file(REMOVE "${_duckdb_binary_dir}/duckdb.zip")
    endif()

    # Download and extract source headers
    if(NOT EXISTS "${_duckdb_source_dir}/duckdb/src/include/duckdb.hpp")
        message(STATUS "Downloading DuckDB source tarball from ${_duckdb_source_url}")
        file(DOWNLOAD "${_duckdb_source_url}"
             "${_duckdb_source_dir}/duckdb-src.tar.gz"
             SHOW_PROGRESS)
        file(ARCHIVE_EXTRACT INPUT "${_duckdb_source_dir}/duckdb-src.tar.gz"
             DESTINATION "${_duckdb_source_dir}")
        file(REMOVE "${_duckdb_source_dir}/duckdb-src.tar.gz")
        # The tarball extracts to duckdb-1.5.5/; rename to duckdb/ for stable path
        file(GLOB _src_subdirs "${_duckdb_source_dir}/*")
        list(FILTER _src_subdirs INCLUDE REGEX "duckdb-1\\.5\\.5$")
        if(_src_subdirs)
            file(RENAME "${_src_subdirs}" "${_duckdb_source_dir}/duckdb")
        endif()
    endif()

    set(DUCKDB_DIR "${_duckdb_binary_dir}" CACHE PATH "" FORCE)
    set(DUCKDB_SRC_DIR "${_duckdb_source_dir}/duckdb" CACHE PATH "" FORCE)
else()
    message(FATAL_ERROR "Both DUCKDB_DIR and DUCKDB_SRC_DIR must be set together.")
endif()

# Validate
set(DUCKDB_LIBRARY ${DUCKDB_DIR}/libduckdb_static.a)
if(NOT EXISTS ${DUCKDB_LIBRARY})
    message(FATAL_ERROR "DuckDB static library not found at ${DUCKDB_LIBRARY}")
endif()

set(DUCKDB_INCLUDE_DIR ${DUCKDB_SRC_DIR}/src/include)
if(NOT EXISTS ${DUCKDB_INCLUDE_DIR}/duckdb.hpp)
    message(FATAL_ERROR "DuckDB header duckdb.hpp not found at ${DUCKDB_INCLUDE_DIR}")
endif()

message(STATUS "Using pre-built DuckDB from ${DUCKDB_DIR} with headers from ${DUCKDB_SRC_DIR}")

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

# DuckDB include path (set above from pre-built binaries or user-provided path)

target_include_directories(featac PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${httplib_SOURCE_DIR}
    ${TA_LIB_INCLUDE_DIR}
    ${DUCKDB_INCLUDE_DIR}
)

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

install(TARGETS featac RUNTIME DESTINATION bin)
install(DIRECTORY config/ DESTINATION etc/featac)
