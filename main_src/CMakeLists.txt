cmake_minimum_required(VERSION 3.20)
project(prosophor_core VERSION ${PACKAGE_VERSION_CLEAN} LANGUAGES CXX C)

# ---- 通用依赖查找（各形态/各 target 共享；CURL/OpenSSL/OpenMP 已在根 CMakeLists）----
find_package(Threads REQUIRED)

# ============================================================================
# 应用形态选择（每个应用一个正向开关；一次构建仅一个形态）
#   PROSOPHOR_NUTRIBOT / PROSOPHOR_SDL_UI / PROSOPHOR_AICODING
#   三者全关 -> 默认 ai_coding（与 prosophor 历史默认一致）
# ============================================================================
set(_FORM_COUNT 0)
foreach(_form PROSOPHOR_NUTRIBOT PROSOPHOR_SDL_UI PROSOPHOR_AICODING)
    if(${_form})
        math(EXPR _FORM_COUNT "${_FORM_COUNT} + 1")
    endif()
endforeach()
if(_FORM_COUNT GREATER 1)
    message(FATAL_ERROR
        "应用形态互斥：PROSOPHOR_NUTRIBOT / PROSOPHOR_SDL_UI / PROSOPHOR_AICODING "
        "一次只能开启一个")
endif()
if(_FORM_COUNT EQUAL 0)
    set(PROSOPHOR_AICODING ON CACHE BOOL "Build ai_coding terminal application (default form)" FORCE)
    message(STATUS "未指定应用形态 -> 默认 ai_coding")
endif()
unset(_FORM_COUNT)

# 形态宏提前定义：prosophor_core（provider_router 等）编译期即可见
if(PROSOPHOR_NUTRIBOT)
    add_compile_definitions(PROSOPHOR_NUTRIBOT)
    # 与 PROSOPHOR_HAS_SHERPA 对称的语音 provider 能力宏
    add_compile_definitions(PROSOPHOR_HAS_AIDVOICE)
endif()

# ============================================================================
# prosophor_core: common + platform + core logic (single static library)
# Used by both TUI and SDL builds
# ============================================================================
file(GLOB_RECURSE CORE_SOURCES_ALL
    ${CMAKE_CURRENT_LIST_DIR}/base/common/*.cc
    ${CMAKE_CURRENT_LIST_DIR}/base/network/*.cc
    ${CMAKE_CURRENT_LIST_DIR}/base/voice_interaction/*.cc
    ${CMAKE_CURRENT_LIST_DIR}/base/voice_interaction/rtc_wrapper/rtc/*.c
    ${CMAKE_CURRENT_LIST_DIR}/prosophor_core/*.cc
)

# Platform-specific sources
if(WIN32)
    set(PLATFORM_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/base/platform/platform.cc
        ${CMAKE_CURRENT_LIST_DIR}/base/platform/input_handler_win32.cc
        ${CMAKE_CURRENT_LIST_DIR}/base/platform/pipe_handler_win32.cc
        ${CMAKE_CURRENT_LIST_DIR}/base/platform/desktop_capture_win32.cc
        ${CMAKE_CURRENT_LIST_DIR}/base/platform/desktop_uia_win32.cc
    )
else()
    set(PLATFORM_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/base/platform/platform.cc
        ${CMAKE_CURRENT_LIST_DIR}/base/platform/input_handler_posix.cc
        ${CMAKE_CURRENT_LIST_DIR}/base/platform/pipe_handler_posix.cc
        ${CMAKE_CURRENT_LIST_DIR}/base/platform/desktop_capture_stub.cc
        ${CMAKE_CURRENT_LIST_DIR}/base/platform/desktop_uia_stub.cc
    )
endif()
list(APPEND CORE_SOURCES_ALL ${PLATFORM_SOURCES})

# 绿豆 TTS / 芝麻 G2P 单文件引擎是 vendored 第三方代码（内嵌在 lvdou_tts_provider.cc 里）：
# 对该 TU 关闭告警避免 -Werror 命中
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties(
        ${CMAKE_CURRENT_LIST_DIR}/base/voice_interaction/providers/tts/lvdou_tts_provider.cc
        PROPERTIES COMPILE_OPTIONS "-w")
endif()

if(NOT PROSOPHOR_BUILD_LLAMA)
    list(FILTER CORE_SOURCES_ALL EXCLUDE REGEX "llamacpp_provider\\.cc$")
endif()

# ---- WebSocket 相关门禁：结论由根 CMakeLists 自动探测（PROSOPHOR_CURL_HAS_WS /
#      PROSOPHOR_BROWSER_TOOLS_AVAILABLE），这里只消费，不接受手工入参 ----
# edge-tts：TUI/NUTRIBOT 终端/板级形态不带（语音链路只在 SDL/WEB）
if(PROSOPHOR_NUTRIBOT OR PROSOPHOR_AICODING)
    list(FILTER CORE_SOURCES_ALL EXCLUDE REGEX "edge_tts_provider\\.cc$")
    add_compile_definitions(PROSOPHOR_NO_EDGE_TTS)
endif()

if(NOT PROSOPHOR_CURL_HAS_WS)
    list(FILTER CORE_SOURCES_ALL EXCLUDE REGEX "edge_tts_provider\\.cc$")
    add_compile_definitions(PROSOPHOR_NO_EDGE_TTS)
endif()

# websocket_client 依赖 curl_ws_*：nutribot 板级形态与低版本 libcurl 剔除。
# 内建浏览器工具（CDP over WebSocket）与 curl 能力同进同出；browser_js/browser_detect
# 是纯函数，保留以支持单元测试。
if(PROSOPHOR_NUTRIBOT OR NOT PROSOPHOR_CURL_HAS_WS)
    list(FILTER CORE_SOURCES_ALL EXCLUDE REGEX "websocket_client\\.cc$")
    # IM Bot 依赖 wss：无 ws 形态只编译 stub（services/im_bot.cc 内门控）
    add_compile_definitions(PROSOPHOR_NO_WS_CLIENT)
endif()

if(NOT PROSOPHOR_BROWSER_TOOLS_AVAILABLE)
    list(FILTER CORE_SOURCES_ALL EXCLUDE REGEX "tools/browser_tools/(browser_session|browser_tools)\\.cc$")
    add_compile_definitions(PROSOPHOR_NO_BROWSER_TOOLS)
endif()

# ALSA 是 nutribot 常驻回路的音频后端；其他形态由 media_engine 负责音频 I/O
if(NOT PROSOPHOR_NUTRIBOT)
    list(FILTER CORE_SOURCES_ALL EXCLUDE REGEX "voice_interaction/audio/alsa_audio_io\\.cc$")
endif()

# aidgen LLM provider 源在 core GLOB 内；仅 nutribot 形态使用。
# aidgen_provider.cc 是仓库内唯一包含 aidgen.hpp / aidlite.hpp / opencv 的文件
# （SDK 接入点），必须过滤——否则非 nutribot 形态会在没有这些头文件的环境里编译它。
# aidvoice（本地 ASR/TTS）同理：aidvoice_asr_provider.cc / aidvoice_tts_provider.cc
# 是 aidvoice.hpp 的唯一接入点；两处文件命名保持 aidvoice_ 前缀以利单条正则。
# 过滤须在 add_library(prosophor_core) 前执行（链接段见下方 nutribot 形态段）
if(NOT PROSOPHOR_NUTRIBOT)
    list(FILTER CORE_SOURCES_ALL EXCLUDE REGEX "aidgen_provider\\.cc$")
    list(FILTER CORE_SOURCES_ALL EXCLUDE REGEX "aidvoice_(asr|tts)_provider\\.cc$")
endif()

# sherpa-onnx 本地语音：仅 Windows SDL 构建启用（需要随包分发的运行时 DLL）
if(NOT PROSOPHOR_BUILD_SHERPA_VOICE)
    list(FILTER CORE_SOURCES_ALL EXCLUDE REGEX "sherpa_(asr|tts)_provider\\.cc$")
endif()

add_library(prosophor_core STATIC ${CORE_SOURCES_ALL})

target_include_directories(prosophor_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/prosophor_core>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/base>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/base/voice_interaction>
)


target_compile_definitions(prosophor_core PUBLIC
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    PROSOPHOR_VERSION="${PROJECT_VERSION}"
)

target_link_libraries(prosophor_core
    PUBLIC
        spdlog::spdlog
        nlohmann_json::nlohmann_json
    PRIVATE
        CURL::libcurl
        OpenSSL::SSL
        OpenSSL::Crypto
)

if(WIN32)
    # gdiplus/ole32: 桌面截图 PNG 编码；dwmapi/shcore: DWM 可见边框与每显示器 DPI
    target_link_libraries(prosophor_core PUBLIC ws2_32 bcrypt iphlpapi gdiplus ole32
                                                     oleaut32 dwmapi shcore uuid)
endif()

if(PROSOPHOR_BUILD_SHERPA_VOICE)
    target_compile_definitions(prosophor_core PUBLIC PROSOPHOR_HAS_SHERPA)
    target_include_directories(prosophor_core SYSTEM PRIVATE ${SHERPA_ONNX_INCLUDE})
    target_link_libraries(prosophor_core PRIVATE ${SHERPA_ONNX_IMPORT_LIB})
endif()

if(PROSOPHOR_BUILD_LLAMA)
    target_include_directories(prosophor_core
        PUBLIC
            SYSTEM ${CMAKE_SOURCE_DIR}/thirdparty_src/llamacpp-src
            SYSTEM ${CMAKE_SOURCE_DIR}/thirdparty_src/llamacpp-src/common
            SYSTEM ${CMAKE_SOURCE_DIR}/thirdparty_src/llamacpp-src/ggml/include
    )
    target_compile_definitions(prosophor_core PUBLIC PROSOPHOR_HAS_LOCAL_MODEL)
    target_link_libraries(prosophor_core PUBLIC llama ggml llama-common)
endif()

# ============================================================================
# web_server 应用（正向开关 PROSOPHOR_WEB=ON；默认 OFF，需要时显式开启）
# HTTP + WebSocket 多用户服务端(prosophor_web)。含 IM 渠道层(原 im_gateway):
# channel.h(ImChannel 抽象)+ web_gateway(会话编排)+ web_channel + web_protocol。
# 依赖 prosophor_core;不链接 SDL/media_engine/components 等 UI 层。
# httplib 单头文件走 SYSTEM include（需先 vendor 到 thirdparty_src/cpp-httplib）。
# ============================================================================
if(PROSOPHOR_WEB)
    if(NOT EXISTS ${CMAKE_SOURCE_DIR}/thirdparty_src/cpp-httplib/httplib.h)
        message(FATAL_ERROR
            "PROSOPHOR_WEB=ON 需要 cpp-httplib 头文件，请先 vendor：\n"
            "  git clone --depth 1 https://github.com/yhirose/cpp-httplib "
            "${CMAKE_SOURCE_DIR}/thirdparty_src/cpp-httplib")
    endif()

    file(GLOB_RECURSE WEB_SERVER_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/web_server/*.cc
    )
    list(FILTER WEB_SERVER_SOURCES EXCLUDE REGEX "main_web\\.cc$")

    add_library(prosophor_web_server STATIC ${WEB_SERVER_SOURCES})

    target_include_directories(prosophor_web_server
        SYSTEM PUBLIC ${CMAKE_SOURCE_DIR}/thirdparty_src/cpp-httplib
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/web_server>
    )

    target_link_libraries(prosophor_web_server
        PUBLIC prosophor_core
    )

    if(WIN32)
        target_link_libraries(prosophor_web_server PUBLIC ws2_32)
    endif()

    add_executable(prosophor_web
        ${CMAKE_CURRENT_LIST_DIR}/web_server/main_web.cc
        ${CMAKE_CURRENT_LIST_DIR}/resources/app.rc
    )

    # include 路径经 prosophor_web_server 的 PUBLIC BUILD_INTERFACE 传递
    target_link_libraries(prosophor_web PRIVATE prosophor_web_server)

    # llama-common 自带 vendor cpp-httplib(v0.45,编译为静态库),与本项目 v0.53
    # header-only 符号冲突;取第一个定义(本项目 v0.53,API 向后兼容)。
    target_link_options(prosophor_web PRIVATE "-Wl,--allow-multiple-definition")

    # 前端产物(可选:PROSOPHOR_BUILD_WEB_FRONTEND=ON 时 npm 构建,默认 OFF)
    option(PROSOPHOR_BUILD_WEB_FRONTEND "Build web frontend via npm" OFF)
    if(PROSOPHOR_BUILD_WEB_FRONTEND)
        find_program(NPM_EXECUTABLE npm)
        if(NPM_EXECUTABLE)
            add_custom_target(prosophor_web_frontend
                COMMAND ${NPM_EXECUTABLE} ci
                COMMAND ${NPM_EXECUTABLE} run build
                WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/web
                BYPRODUCTS ${CMAKE_SOURCE_DIR}/web/dist
                COMMENT "Building web frontend (npm ci && npm run build)"
            )
            add_dependencies(prosophor_web prosophor_web_frontend)
        else()
            message(WARNING "PROSOPHOR_BUILD_WEB_FRONTEND=ON but npm not found; frontend skipped")
        endif()
    endif()

    # 安装（随 web 段）
    install(TARGETS prosophor_web DESTINATION bin)
    # 尾部斜杠:把 dist 内容直接装进 bin/web-dist(运行时静态根),而不是 web-dist/dist
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/web/dist/ DESTINATION bin/web-dist OPTIONAL)
endif()

# ============================================================================
# ai_coding 应用（正向开关 PROSOPHOR_AICODING；形态互斥见文件顶部）
# ============================================================================
if(PROSOPHOR_AICODING)
    add_compile_definitions(PROSOPHOR_AICODING)
    file(GLOB_RECURSE TUI_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/ai_coding/*.cc
    )

    # 终端运行：无 GUI 资源文件
    add_executable(prosophor ${TUI_SOURCES} main.cc)

    target_include_directories(prosophor PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/ai_coding
    )

    target_link_libraries(prosophor PRIVATE prosophor_core)
endif()

# ============================================================================
# SDL build: prosophor_core + media_engine + virtual_sprite
# ============================================================================
if(PROSOPHOR_SDL_UI)
    add_subdirectory(base/media_engine)

    target_compile_definitions(media_engine PRIVATE PROSOPHOR_VERSION="${PROJECT_VERSION}")

    add_compile_definitions(PROSOPHOR_SDL_UI)

    # components/ 已并入 virtual_sprite/（virtual_sprite/components/），
    # GLOB_RECURSE 自动覆盖，不再单独 glob。
    file(GLOB_RECURSE GUI_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/virtual_sprite/*.cc
    )
    add_executable(prosophor
        main.cc
        ${GUI_SOURCES}
        ${CMAKE_CURRENT_LIST_DIR}/resources/app.rc
    )

    set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/resources/app.rc
        PROPERTIES SOURCE_FILE_DEPENDENCIES ${CMAKE_CURRENT_LIST_DIR}/resources/app.ico
    )

    # if(CMAKE_BUILD_TYPE MATCHES "Release|RelWithDebInfo|MinSizeRel")
    if(WIN32)
        set_target_properties(prosophor PROPERTIES WIN32_EXECUTABLE TRUE)
    endif()

    target_include_directories(prosophor PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/base
        ${CMAKE_CURRENT_SOURCE_DIR}/virtual_sprite
    )

    target_link_libraries(prosophor PRIVATE
        prosophor_core
        media_engine
    )
endif()


# ============================================================================
# nutribot 形态（PROSOPHOR_NUTRIBOT=ON）：QNN 本地 NPU 营养管家
#   无模块级 CMakeLists（同 ai_coding/web_server：源由本文件 GLOB 收编）；
#   单测源码位于仓库顶级 tests/nutribot/（零依赖微框架）。
#   统一入口 main_src/main.cc 按宏 PROSOPHOR_NUTRIBOT 分支（已预埋）。
# ============================================================================
if(PROSOPHOR_NUTRIBOT)
    # opencv 头路径（本段内多处共用；静态库 PRIVATE 的 include 不传导给 exe，
    # 故 prosophor_core 与 prosophor 各自要写一次 —— 见下方 opencv 链接段）
    set(NR_OPENCV_INCLUDE /usr/include/opencv4)

    file(GLOB_RECURSE NUTRIBOT_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/nutribot/*.cc
    )
    add_executable(prosophor
        main.cc
        ${NUTRIBOT_SOURCES}
    )
    target_include_directories(prosophor PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/nutribot
        ${CMAKE_CURRENT_SOURCE_DIR}/prosophor_core
        ${CMAKE_CURRENT_SOURCE_DIR}/base
    )
    # aidgen LLM provider：随 prosophor_core 链接（nutribot 形态硬依赖，NPU 本地推理；
    # 缺 SDK 直接配置失败；源过滤见 core 收集段）
    find_library(NR_AIDGEN_LIB NAMES aidgen PATHS /usr/local/lib REQUIRED)
    target_include_directories(prosophor_core PRIVATE /usr/local/include)
    target_link_libraries(prosophor_core PRIVATE ${NR_AIDGEN_LIB})
    target_link_options(prosophor_core PRIVATE "-Wl,-rpath,/usr/local/lib")
    message(STATUS "aidgen-sdk：已并入 prosophor_core（nutribot 硬依赖，NPU 本地推理）")

    # aidvoice 语音（本地 ASR/TTS）：SenseVoiceSmall + MeloTTS，NPU 离线推理；
    # 头/库路径与 rpath 同上（/usr/local/include + /usr/local/lib 已就位）
    find_library(NR_AIDVOICE_LIB NAMES aidvoice PATHS /usr/local/lib REQUIRED)
    target_link_libraries(prosophor_core PRIVATE ${NR_AIDVOICE_LIB})
    message(STATUS "aidvoice-sdk：已并入 prosophor_core（ASR/TTS 本地 NPU）")

    # aidgen-vl 多模态：aidlite(视觉编码器) + opencv(图像解码/缩放) ——
    # 官方 aidmlm 例程同配方；视觉链路内联在 aidgen_provider.cc
    # （open include 变量 NR_OPENCV_INCLUDE 在本段开头定义）
    find_library(NR_AIDLITE_LIB NAMES aidlite PATHS /usr/local/lib REQUIRED)
    find_library(NR_OPENCV_CORE NAMES opencv_core REQUIRED)
    find_library(NR_OPENCV_IMGPROC NAMES opencv_imgproc REQUIRED)
    find_library(NR_OPENCV_IMGCODECS NAMES opencv_imgcodecs REQUIRED)
    target_include_directories(prosophor_core PRIVATE ${NR_OPENCV_INCLUDE})
    target_link_libraries(prosophor_core PRIVATE
        ${NR_AIDLITE_LIB} ${NR_OPENCV_CORE} ${NR_OPENCV_IMGPROC} ${NR_OPENCV_IMGCODECS})
    message(STATUS "aidlite + opencv：已并入 prosophor_core（aidgen-vl 视觉链路）")

    # 音频 I/O：ALSA 直连（voice_interaction/audio/alsa_audio_io.cc）
    find_package(ALSA REQUIRED)
    add_compile_definitions(PROSOPHOR_HAS_ALSA)
    target_link_libraries(prosophor_core PRIVATE ALSA::ALSA)
    # robot 控制工具走 base HttpClient；curl 随 core 传播，这里显式写一份
    target_link_libraries(prosophor PRIVATE prosophor_core CURL::libcurl asound)
endif()

# ---- 主形态 prosophor 安装（置于文件尾：nutribot 形态的 prosophor 在此才定义；
#       prosophor_web 的安装在其 web 段内，见上）----
install(TARGETS prosophor DESTINATION bin)

# ============================================================================
# Compiler flags（置于文件尾：此时全部 target 已定义完毕 ——
#   nutribot 段新增的 nr_core/prosophor 等一并覆盖，无需逐段打补丁；
#   新增 target 加入列表即可；TARGET 守卫容忍条件形态未开启的情况）
# ============================================================================
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(PROSOPHOR_COMPILE_OPTIONS -Wall -Wextra -Wpedantic -Wshadow -Werror -O2)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(PROSOPHOR_COMPILE_OPTIONS /W4 /WX /Od /RTC1 /EHsc)
    else()
        set(PROSOPHOR_COMPILE_OPTIONS /W4 /WX /O2 /EHsc)
    endif()
endif()
foreach(_tgt prosophor_core prosophor prosophor_web_server prosophor_web
             nr_core)
    if(PROSOPHOR_COMPILE_OPTIONS AND TARGET ${_tgt})
        target_compile_options(${_tgt} PRIVATE ${PROSOPHOR_COMPILE_OPTIONS})
    endif()
endforeach()
unset(_tgt)
