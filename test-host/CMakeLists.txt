cmake_minimum_required(VERSION 3.16)
project(esp_miner_host_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(ENABLE_LIBFUZZER "Build with Clang libFuzzer (-fsanitize=fuzzer)" OFF)

set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

set(COMMON_SANITIZER_FLAGS -g -O1 -fno-omit-frame-pointer -Wall -Wextra -Werror -Wno-format -Wno-unused-parameter -Wno-unused-function)
if(ENABLE_LIBFUZZER)
    list(APPEND COMMON_SANITIZER_FLAGS -fsanitize=fuzzer,address,undefined)
else()
    list(APPEND COMMON_SANITIZER_FLAGS -fsanitize=address,undefined)
endif()

function(configure_fuzz_target TARGET_NAME)
    target_include_directories(${TARGET_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/stubs
        ${REPO_ROOT}/components/stratum/include
        ${REPO_ROOT}/components/stratum_v2/include
        ${REPO_ROOT}/components/mining_job/include
        ${REPO_ROOT}/components/yyjson/yyjson/src
        ${REPO_ROOT}/components/asic/include
        ${REPO_ROOT}/components/asic/private_include
    )
    if(ENABLE_LIBFUZZER)
        target_compile_definitions(${TARGET_NAME} PRIVATE USE_LIBFUZZER)
    endif()
    target_compile_options(${TARGET_NAME} PRIVATE ${COMMON_SANITIZER_FLAGS})
    target_link_options(${TARGET_NAME} PRIVATE ${COMMON_SANITIZER_FLAGS})
    target_link_libraries(${TARGET_NAME} PRIVATE m)
endfunction()

set_source_files_properties(${REPO_ROOT}/components/stratum/base58.c PROPERTIES
    COMPILE_OPTIONS "-Wno-unused-parameter"
)
if(ENABLE_LIBFUZZER)
    set_source_files_properties(${REPO_ROOT}/components/yyjson/yyjson/src/yyjson.c PROPERTIES
        COMPILE_OPTIONS "-Wno-uninitialized;-fno-sanitize=fuzzer,address,undefined;-O2"
    )
else()
    set_source_files_properties(${REPO_ROOT}/components/yyjson/yyjson/src/yyjson.c PROPERTIES
        COMPILE_OPTIONS "-Wno-uninitialized;-Wno-maybe-uninitialized;-fno-sanitize=address,undefined;-O2"
    )
endif()

# 1. Coinbase decoder fuzzer
add_executable(fuzz_coinbase_decoder
    fuzz_coinbase_decoder.c
    stubs/psa_sha256_stub.c
    ${REPO_ROOT}/components/stratum/coinbase_decoder.c
    ${REPO_ROOT}/components/stratum/segwit_addr.c
    ${REPO_ROOT}/components/stratum/base58.c
    ${REPO_ROOT}/components/stratum/utils.c
)
configure_fuzz_target(fuzz_coinbase_decoder)

# 2. Stratum V1 (rx stream + JSON-RPC + yyjson + url_decode) fuzzer
add_executable(fuzz_stratum_v1
    fuzz_stratum_v1.c
    stubs/psa_sha256_stub.c
    stubs/mock_transport.c
    ${REPO_ROOT}/components/stratum/stratum_api.c
    ${REPO_ROOT}/components/stratum/stratum_rx_stream.c
    ${REPO_ROOT}/components/stratum/hash_bytes.c
    ${REPO_ROOT}/components/stratum/utils.c
    ${REPO_ROOT}/components/mining_job/miner_job.c
    ${REPO_ROOT}/components/yyjson/yyjson/src/yyjson.c
)
configure_fuzz_target(fuzz_stratum_v1)

# 3. Stratum V2 binary frame & message parser fuzzer
add_executable(fuzz_sv2_protocol
    fuzz_sv2_protocol.c
    stubs/psa_sha256_stub.c
    stubs/mock_transport.c
    ${REPO_ROOT}/components/stratum_v2/sv2_protocol.c
    ${REPO_ROOT}/components/stratum/utils.c
    ${REPO_ROOT}/components/mining_job/miner_job.c
)
configure_fuzz_target(fuzz_sv2_protocol)

# 4. ASIC serial frame parser & CRC fuzzer
add_executable(fuzz_asic_serial_frame
    fuzz_asic_serial_frame.c
    stubs/psa_sha256_stub.c
    ${REPO_ROOT}/components/asic/asic_common.c
    ${REPO_ROOT}/components/asic/crc.c
    ${REPO_ROOT}/components/stratum/utils.c
)
configure_fuzz_target(fuzz_asic_serial_frame)
