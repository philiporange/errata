cmake_minimum_required(VERSION 3.18)
project(errata C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(ERRATA_ENABLE_CUDA "Enable CUDA GPU mining" ON)

find_package(OpenSSL REQUIRED)
find_package(CURL REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(MHD REQUIRED libmicrohttpd)

set(SOURCES
    src/main.c
    src/config.c
    src/crypto/crypto_util.c
    src/crypto/crypto_eddsa.c
    src/crypto/ed25519/fe.c
    src/crypto/ed25519/ge.c
    src/crypto/ed25519/sc.c
    src/crypto/ed25519/sha512.c
    src/crypto/ed25519/sign.c
    src/crypto/ed25519/verify.c
    src/crypto/ed25519/keypair.c
    src/crypto/ed25519/seed.c
    src/crypto/ed25519/key_exchange.c
    src/crypto/ed25519/add_scalar.c
    src/json/json_serialize.c
    src/blockchain/block.c
    src/blockchain/transaction.c
    src/blockchain/blockchain.c
    src/operator/wallet.c
    src/operator/operator.c
    src/operator/tx_builder.c
    src/miner/miner.c
    src/node/node.c
    src/server/server.c
    src/util/db.c
    src/util/log.c
    src/util/strbuilder.c
    vendor/cJSON/cJSON.c
)

if(ERRATA_ENABLE_CUDA)
    include(CheckLanguage)
    check_language(CUDA)
    if(CMAKE_CUDA_COMPILER)
        enable_language(CUDA)
        add_definitions(-DERRATA_CUDA_ENABLED)
        list(APPEND SOURCES src/miner/miner_gpu.cu)
        message(STATUS "CUDA GPU mining enabled")
    else()
        message(STATUS "CUDA compiler not found, GPU mining disabled")
    endif()
endif()

add_executable(errata ${SOURCES})

target_include_directories(errata PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/crypto/ed25519
    ${CMAKE_SOURCE_DIR}/vendor/cJSON
    ${MHD_INCLUDE_DIRS}
)

target_link_libraries(errata
    OpenSSL::Crypto
    CURL::libcurl
    Threads::Threads
    ${MHD_LIBRARIES}
    m
)

target_link_directories(errata PRIVATE ${MHD_LIBRARY_DIRS})

# Test executables
add_executable(test_crypto test/test_crypto.c
    src/config.c
    src/crypto/crypto_util.c
    src/crypto/crypto_eddsa.c
    src/crypto/ed25519/fe.c
    src/crypto/ed25519/ge.c
    src/crypto/ed25519/sc.c
    src/crypto/ed25519/sha512.c
    src/crypto/ed25519/sign.c
    src/crypto/ed25519/verify.c
    src/crypto/ed25519/keypair.c
    src/crypto/ed25519/seed.c
    src/crypto/ed25519/key_exchange.c
    src/crypto/ed25519/add_scalar.c
    src/json/json_serialize.c
    src/blockchain/block.c
    src/blockchain/transaction.c
    src/util/strbuilder.c
    src/util/log.c
    vendor/cJSON/cJSON.c
)
target_include_directories(test_crypto PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/crypto/ed25519
    ${CMAKE_SOURCE_DIR}/vendor/cJSON
)
target_link_libraries(test_crypto OpenSSL::Crypto m)

add_executable(test_hashes test/test_hashes.c
    src/config.c
    src/crypto/crypto_util.c
    src/crypto/crypto_eddsa.c
    src/crypto/ed25519/fe.c
    src/crypto/ed25519/ge.c
    src/crypto/ed25519/sc.c
    src/crypto/ed25519/sha512.c
    src/crypto/ed25519/sign.c
    src/crypto/ed25519/verify.c
    src/crypto/ed25519/keypair.c
    src/crypto/ed25519/seed.c
    src/crypto/ed25519/key_exchange.c
    src/crypto/ed25519/add_scalar.c
    src/json/json_serialize.c
    src/blockchain/block.c
    src/blockchain/transaction.c
    src/blockchain/blockchain.c
    src/operator/wallet.c
    src/operator/operator.c
    src/operator/tx_builder.c
    src/util/db.c
    src/util/strbuilder.c
    src/util/log.c
    vendor/cJSON/cJSON.c
)
target_include_directories(test_hashes PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/crypto/ed25519
    ${CMAKE_SOURCE_DIR}/vendor/cJSON
)
target_link_libraries(test_hashes OpenSSL::Crypto m)
