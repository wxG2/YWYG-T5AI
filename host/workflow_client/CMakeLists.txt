cmake_minimum_required(VERSION 3.20)

set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

project(ywyg_workflow_client C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

find_package(Threads REQUIRED)

set(BUILD_TESTING OFF CACHE BOOL "Disable third-party tests" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "Disable third-party tests" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "Disable mbedTLS programs" FORCE)
set(ENABLE_CJSON_TEST OFF CACHE BOOL "Disable cJSON tests" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "Disable mbedTLS -Werror" FORCE)

add_compile_options($<$<COMPILE_LANG_AND_ID:C,AppleClang>:-Wno-unknown-warning-option>)

set(THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/sdk")

set(mbedtls_source_dir "${THIRD_PARTY_DIR}/mbedtls")
set(cjson_source_dir "${THIRD_PARTY_DIR}/cJSON")
set(corehttp_source_dir "${THIRD_PARTY_DIR}/coreHTTP")
set(coremqtt_source_dir "${THIRD_PARTY_DIR}/coreMQTT")

if(NOT TARGET MbedTLS::mbedtls)
    add_subdirectory("${mbedtls_source_dir}" "${CMAKE_BINARY_DIR}/third_party/mbedtls" EXCLUDE_FROM_ALL)
endif()

if(NOT TARGET cjson AND NOT TARGET cJSON)
    add_subdirectory("${cjson_source_dir}" "${CMAKE_BINARY_DIR}/third_party/cJSON" EXCLUDE_FROM_ALL)
endif()

if(TARGET cjson)
    set(AGENTIC_KIT_CJSON_TARGET cjson)
elseif(TARGET cJSON)
    set(AGENTIC_KIT_CJSON_TARGET cJSON)
else()
    message(FATAL_ERROR "cJSON target was not created")
endif()

if(TARGET MbedTLS::mbedtls)
    set(AGENTIC_KIT_MBEDTLS_TARGETS MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
else()
    set(AGENTIC_KIT_MBEDTLS_TARGETS mbedtls mbedx509 mbedcrypto)
endif()

set(COMMON_DIR "${SDK_DIR}/common")
set(PAL_DIR "${SDK_DIR}/pal")
set(AI_TCP_DIR "${SDK_DIR}/modules/rtc-tcp-client")
set(IOT_CLIENT_DIR "${SDK_DIR}/modules/iot-client")

add_library(core_http STATIC
    "${corehttp_source_dir}/source/core_http_client.c"
    "${corehttp_source_dir}/source/dependency/3rdparty/llhttp/src/api.c"
    "${corehttp_source_dir}/source/dependency/3rdparty/llhttp/src/http.c"
    "${corehttp_source_dir}/source/dependency/3rdparty/llhttp/src/llhttp.c"
)
target_include_directories(core_http PUBLIC
    "${corehttp_source_dir}/source/include"
    "${corehttp_source_dir}/source/interface"
    "${corehttp_source_dir}/source/dependency/3rdparty/llhttp/include"
    "${COMMON_DIR}"
)
target_link_libraries(core_http PRIVATE agentic_kit_common)

add_library(core_mqtt STATIC
    "${coremqtt_source_dir}/source/core_mqtt.c"
    "${coremqtt_source_dir}/source/core_mqtt_serializer.c"
    "${coremqtt_source_dir}/source/core_mqtt_state.c"
)
target_include_directories(core_mqtt
    PUBLIC
        "${coremqtt_source_dir}/source/include"
        "${coremqtt_source_dir}/source/interface"
    PRIVATE
        "${COMMON_DIR}"
)
target_link_libraries(core_mqtt PRIVATE agentic_kit_common)

add_library(agentic_kit_common STATIC
    "${COMMON_DIR}/log.c"
    "${COMMON_DIR}/tls.c"
    "${COMMON_DIR}/rng.c"
)
target_include_directories(agentic_kit_common PUBLIC
    "${COMMON_DIR}"
    "${PAL_DIR}"
)
target_link_libraries(agentic_kit_common PUBLIC ${AGENTIC_KIT_MBEDTLS_TARGETS})

add_library(agentic_kit_pal STATIC
    "${PAL_DIR}/pal_posix.c"
)
target_include_directories(agentic_kit_pal PUBLIC "${PAL_DIR}")
target_link_libraries(agentic_kit_pal PUBLIC agentic_kit_common Threads::Threads)

add_library(tuya_ai_tcp STATIC
    "${AI_TCP_DIR}/src/tai_attrs.c"
    "${AI_TCP_DIR}/src/tai_client.c"
    "${AI_TCP_DIR}/src/tai_crypto.c"
    "${AI_TCP_DIR}/src/tai_packet.c"
    "${AI_TCP_DIR}/src/tai_pkt_log.c"
    "${AI_TCP_DIR}/src/tai_protocol.c"
    "${AI_TCP_DIR}/src/tai_transport.c"
)
target_include_directories(tuya_ai_tcp PUBLIC
    "${AI_TCP_DIR}/include"
    "${PAL_DIR}"
    "${COMMON_DIR}"
)
target_link_libraries(tuya_ai_tcp PUBLIC agentic_kit_pal agentic_kit_common Threads::Threads)
# Generated image Packets exceed the embedded default reassembly capacity.
target_compile_definitions(tuya_ai_tcp PUBLIC
    AGENTIC_KIT_TAI_FRAG_BUF_SIZE=1048576
    AGENTIC_KIT_TAI_TX_CTRL_BUF_SIZE=16384
)

add_library(tuya_iot_client STATIC
    "${IOT_CLIENT_DIR}/src/atop.c"
    "${IOT_CLIENT_DIR}/src/atop_base.c"
    "${IOT_CLIENT_DIR}/src/cipher_wrapper.c"
    "${IOT_CLIENT_DIR}/src/http_client_interface.c"
    "${IOT_CLIENT_DIR}/src/iot_ai_ctrl.c"
    "${IOT_CLIENT_DIR}/src/iot_atop.c"
    "${IOT_CLIENT_DIR}/src/iot_client.c"
    "${IOT_CLIENT_DIR}/src/iot_client_message.c"
    "${IOT_CLIENT_DIR}/src/iot_dns.c"
    "${IOT_CLIENT_DIR}/src/iot_dp.c"
    "${IOT_CLIENT_DIR}/src/iot_on_boarding.c"
    "${IOT_CLIENT_DIR}/src/iot_ota.c"
    "${IOT_CLIENT_DIR}/src/iot_ota_verify.c"
    "${IOT_CLIENT_DIR}/src/iot_pal_defaults.c"
    "${IOT_CLIENT_DIR}/src/mqtt.c"
)
target_include_directories(tuya_iot_client PUBLIC
    "${IOT_CLIENT_DIR}/include"
    "${IOT_CLIENT_DIR}/src"
    "${cjson_source_dir}"
    "${PAL_DIR}"
    "${COMMON_DIR}"
)
target_link_libraries(tuya_iot_client PUBLIC
    ${AGENTIC_KIT_CJSON_TARGET}
    agentic_kit_pal
    agentic_kit_common
    core_http
    core_mqtt
    Threads::Threads
)

add_executable(workflow_variables_demo
    "${CMAKE_CURRENT_SOURCE_DIR}/src/workflow_variables_demo.c"
)
target_link_libraries(workflow_variables_demo PRIVATE
    tuya_ai_tcp
    tuya_iot_client
    agentic_kit_pal
)

add_executable(workflow_media_test EXCLUDE_FROM_ALL tests/test_response_media.c)
target_link_libraries(workflow_media_test PRIVATE tuya_ai_tcp tuya_iot_client agentic_kit_pal)
