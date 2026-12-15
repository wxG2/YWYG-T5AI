set(APP_PATH ${CMAKE_CURRENT_LIST_DIR})
get_filename_component(APP_NAME ${APP_PATH} NAME)
add_library(${EXAMPLE_LIB})

if(NOT TARGET tuya_cloud_service)
    message(FATAL_ERROR "tuya_cloud_service target is required for standalone BLE testing")
endif()
# Let the BLE test module initialize the stack before Tuya's netmgr does.
target_compile_definitions(tuya_cloud_service PRIVATE YWYG_DISABLE_TUYA_BLE_MANAGER=1)

# Build the TuyaOpen KV change from a private copy so other apps keep their SDK unchanged.
set(SDK_KV_SOURCE "${TOP_SOURCE_DIR}/src/tal_kv/src/tal_kv.c")
set(YWYG_KV_PATCH "${APP_PATH}/patches/tuyaopen-kv-psram.patch")
set(YWYG_KV_DIR "${CMAKE_CURRENT_BINARY_DIR}/ywyg-sdk")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${YWYG_KV_PATCH}")
configure_file("${SDK_KV_SOURCE}" "${YWYG_KV_DIR}/tal_kv.c" COPYONLY)
find_package(Git REQUIRED)
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${CMAKE_CURRENT_BINARY_DIR}"
            "${GIT_EXECUTABLE}" apply "${YWYG_KV_PATCH}"
    WORKING_DIRECTORY "${YWYG_KV_DIR}"
    COMMAND_ERROR_IS_FATAL ANY
)
get_target_property(SDK_KV_SOURCES tal_kv SOURCES)
list(REMOVE_ITEM SDK_KV_SOURCES "${SDK_KV_SOURCE}")
set_property(TARGET tal_kv PROPERTY SOURCES "${SDK_KV_SOURCES}")
target_sources(tal_kv PRIVATE "${YWYG_KV_DIR}/tal_kv.c")

file(GLOB CHAT_CONFIG CONFIGURE_DEPENDS "${APP_PATH}/include/chat_config.h")
if(CHAT_CONFIG)
    target_compile_definitions(${EXAMPLE_LIB} PRIVATE CHAT_CONFIGURED=1)
endif()
file(GLOB PAIRING_CONFIG CONFIGURE_DEPENDS "${APP_PATH}/include/camera_pairing_config.h")
if(PAIRING_CONFIG)
    target_compile_definitions(${EXAMPLE_LIB} PRIVATE CAMERA_PAIRING_CONFIGURED=1)
endif()
target_sources(${EXAMPLE_LIB} PRIVATE
    ${APP_PATH}/src/main.c
    ${APP_PATH}/src/chat_bridge.c
    ${APP_PATH}/src/character_cache.c
    ${APP_PATH}/src/character_ui_art.c
    ${APP_PATH}/src/example_chat.c
    ${APP_PATH}/src/voice_chat.c
    ${APP_PATH}/src/example_camera.c
    ${APP_PATH}/src/example_ble_link.c
    ${APP_PATH}/src/photo_spool.c
    ${APP_PATH}/src/example_ui.c
    ${APP_PATH}/src/example_album.c
    ${APP_PATH}/src/example_image.c
    ${APP_PATH}/src/example_portrait.c
    ${APP_PATH}/src/example_world.c
    ${APP_PATH}/src/world_card_font.c
    ${APP_PATH}/third_party/source-han-sans/chat_font.c
    ${APP_PATH}/src/world_art.c
    ${APP_PATH}/src/world_materials.c
    ${APP_PATH}/src/world_save.c
    ${APP_PATH}/src/world_sync.c
    ${APP_PATH}/src/receiver_http.c
    ${APP_PATH}/src/example_pairing.c
    ${APP_PATH}/third_party/quirc/decode.c
    ${APP_PATH}/third_party/quirc/identify.c
    ${APP_PATH}/third_party/quirc/quirc.c
    ${APP_PATH}/third_party/quirc/version_db.c
)
target_include_directories(${EXAMPLE_LIB} PRIVATE
    ${APP_PATH}/include
    ${APP_PATH}/third_party/quirc
)

# World sheets are optional. The character UI descriptors verify asset sizes.
function(ywyg_embed_asset NAME PATH)
    file(GLOB ASSET CONFIGURE_DEPENDS "${PATH}")
    set(ASSET_BYTES "0")
    if(ASSET)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ASSET}")
        file(READ "${ASSET}" ASSET_HEX HEX)
        string(REGEX REPLACE "(..)" "0x\\1," ASSET_BYTES "${ASSET_HEX}")
    endif()
    set(EMBEDDED_ART_DATA "${EMBEDDED_ART_DATA}static const uint8_t ${NAME}[] __attribute__((aligned(4))) = {${ASSET_BYTES}};\n"
        PARENT_SCOPE)
endfunction()

set(EMBEDDED_ART_DATA "")
set(WORLD_ART_DIR "${APP_PATH}/generated/world")
set(GRAPHICS_DIR "${APP_PATH}/generated/graphics")
ywyg_embed_asset(s_grass_png "${WORLD_ART_DIR}/grass.png")
ywyg_embed_asset(s_road_png "${WORLD_ART_DIR}/road.png")
ywyg_embed_asset(s_player_png "${WORLD_ART_DIR}/player.png")
ywyg_embed_asset(s_house_png "${WORLD_ART_DIR}/house.png")
ywyg_embed_asset(s_fence_png "${GRAPHICS_DIR}/environment/Fences.png")
ywyg_embed_asset(s_tree_png "${GRAPHICS_DIR}/objects/tree_medium.png")

file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ywyg_world_sheets.h" CONTENT "${EMBEDDED_ART_DATA}")

set(EMBEDDED_ART_DATA "")
foreach(asset IN ITEMS card_panel card_start card_back chat_background chat_back_arrow
        chat_idle chat_recording chat_playing chat_question volume_icon wave_0 wave_1 wave_2)
    ywyg_embed_asset(s_${asset}_data "${APP_PATH}/generated/T5AI_CharacterUI/indexed/${asset}.bin")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ywyg_character_ui_art.h" CONTENT "${EMBEDDED_ART_DATA}")
target_include_directories(${EXAMPLE_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
