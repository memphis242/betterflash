cmake_minimum_required(VERSION 3.25)
project(BetterFlash VERSION 0.1.0 LANGUAGES C CXX)
set(BETTERFLASH_VERSION "${PROJECT_VERSION}-beta")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Gui Quick QuickControls2 Sql Network Multimedia TextToSpeech Concurrent)
qt_standard_project_setup(REQUIRES 6.9)
include(cmake/MicroTeX.cmake)
include(cmake/OnnxRuntime.cmake)
include(cmake/SyntaxHighlighting.cmake)
include(cmake/LocalModels.cmake)
include(cmake/ModelArchive.cmake)
include(cmake/LocalSpeech.cmake)
include(GNUInstallDirs)

file(GLOB CORE_SOURCES CONFIGURE_DEPENDS src/core/*.cpp src/core/*.h)
find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/adaptive.inc"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/generate-scheduler.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/server/scheduler.py" "${CMAKE_CURRENT_BINARY_DIR}/adaptive.inc"
    DEPENDS scripts/generate-scheduler.py server/scheduler.py VERBATIM)
add_library(betterflash_core STATIC ${CORE_SOURCES} "${CMAKE_CURRENT_BINARY_DIR}/adaptive.inc")
target_include_directories(betterflash_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
option(BETTERFLASH_DEVELOPMENT_TOOLS "Enable development-only review reset controls" OFF)
if(BETTERFLASH_DEVELOPMENT_TOOLS)
    target_compile_definitions(betterflash_core PUBLIC BETTERFLASH_DEVELOPMENT_TOOLS)
endif()
target_include_directories(betterflash_core PUBLIC src)
target_link_libraries(betterflash_core PUBLIC Qt6::Core Qt6::Gui Qt6::Sql)

file(GLOB MODEL_SOURCES CONFIGURE_DEPENDS src/models/*.cpp src/models/*.h)
add_library(betterflash_models STATIC ${MODEL_SOURCES})
target_include_directories(betterflash_models PUBLIC src)
target_link_libraries(betterflash_models PUBLIC Qt6::Core Qt6::Network Qt6::Concurrent
    PRIVATE betterflash_archive llama-common)
target_compile_options(betterflash_models PRIVATE -Wall -Wextra -Wpedantic)

file(GLOB VOICE_SOURCES CONFIGURE_DEPENDS src/voice/*.cpp src/voice/*.h)
add_library(betterflash_voice STATIC ${VOICE_SOURCES})
target_include_directories(betterflash_voice PUBLIC src)
target_link_libraries(betterflash_voice PUBLIC Qt6::Core Qt6::Multimedia Qt6::TextToSpeech Qt6::Network betterflash_models PRIVATE betterflash_local_speech)

file(GLOB RENDER_SOURCES CONFIGURE_DEPENDS src/render/*.cpp src/render/*.h)
add_library(betterflash_render STATIC ${RENDER_SOURCES})
target_include_directories(betterflash_render PUBLIC src)
target_link_libraries(betterflash_render PUBLIC Qt6::Quick Qt6::Network KF6SyntaxHighlighting PRIVATE betterflash_tex betterflash_core)
file(GLOB CODE_THEMES CONFIGURE_DEPENDS src/render/themes/*.theme)
qt_add_resources(betterflash_render code_themes PREFIX /betterflash-code/themes BASE src/render/themes FILES ${CODE_THEMES})
qt_add_resources(betterflash_render math_assets PREFIX /tex BASE "${microtex_SOURCE_DIR}/res"
    FILES ${MICROTEX_RESOURCES})

file(GLOB INTEGRATION_SOURCES CONFIGURE_DEPENDS src/integrations/*.cpp src/integrations/*.h)
add_library(betterflash_integrations STATIC ${INTEGRATION_SOURCES})
target_include_directories(betterflash_integrations PUBLIC src)
target_link_libraries(betterflash_integrations PUBLIC betterflash_core Qt6::Network Qt6::Gui Qt6::Concurrent betterflash_models)
if(ANDROID)
    set(BETTERFLASH_ANDROID_OPENSSL_LIB_DIR "" CACHE PATH "Directory containing Android arm64 OpenSSL 3 libraries")
    if(NOT EXISTS "${BETTERFLASH_ANDROID_OPENSSL_LIB_DIR}/include/openssl/ssl.h")
        message(FATAL_ERROR "Missing ${BETTERFLASH_ANDROID_OPENSSL_LIB_DIR}/include/openssl/ssl.h. Install matching arm64 OpenSSL 3 headers as described in docs/android-setup.md.")
    endif()
    target_include_directories(betterflash_integrations SYSTEM PRIVATE "${BETTERFLASH_ANDROID_OPENSSL_LIB_DIR}/include")
    target_link_libraries(betterflash_integrations PRIVATE
        "${BETTERFLASH_ANDROID_OPENSSL_LIB_DIR}/libssl_3.so"
        "${BETTERFLASH_ANDROID_OPENSSL_LIB_DIR}/libcrypto_3.so")
else()
    find_package(OpenSSL 3 REQUIRED)
    target_link_libraries(betterflash_integrations PRIVATE OpenSSL::SSL OpenSSL::Crypto)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    qt_add_executable(betterflash-send-sync-token tools/send_sync_token.cpp)
    target_link_libraries(betterflash-send-sync-token PRIVATE betterflash_integrations)
endif()
target_link_libraries(betterflash_voice PRIVATE betterflash_integrations)

file(GLOB SEARCH_SOURCES CONFIGURE_DEPENDS src/search/*.cpp src/search/*.h)
add_library(betterflash_search STATIC ${SEARCH_SOURCES})
target_include_directories(betterflash_search PUBLIC src)
target_link_libraries(betterflash_search PUBLIC betterflash_core betterflash_integrations Qt6::Network Qt6::Concurrent
    betterflash_onnxruntime)
target_compile_options(betterflash_search PRIVATE -Wall -Wextra -Wpedantic)

qt_add_executable(betterflash src/main.cpp src/ui/TextFocusDismissal.cpp src/ui/TextFocusDismissal.h
    src/ui/PitStopDismissKeys.cpp src/ui/PitStopDismissKeys.h
    src/ui/LocalFilePaths.cpp src/ui/LocalFilePaths.h
    src/ui/Clipboard.cpp src/ui/Clipboard.h)
if(NOT ANDROID AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
    include(cmake/LocalWhisper.cmake)
endif()
set(BETTERFLASH_ICON_SIZES 16 24 32 48 64 128 256 512)
set(BETTERFLASH_ICON_FILES)
foreach(icon_size IN LISTS BETTERFLASH_ICON_SIZES)
    list(APPEND BETTERFLASH_ICON_FILES "packaging/icons/${icon_size}x${icon_size}/betterflash.png")
endforeach()
qt_add_resources(betterflash application_icons PREFIX /icons BASE packaging/icons
    FILES ${BETTERFLASH_ICON_FILES})
qt_add_resources(betterflash branding_assets PREFIX /branding BASE packaging/branding
    FILES packaging/branding/walnut.png packaging/branding/walnut-blueberry.png
    packaging/branding/walnut-spinach.png)
qt_add_resources(betterflash logo_study_assets PREFIX /logo-studies BASE packaging/branding/tea-studies
    FILES packaging/branding/tea-studies/tea-01-ceramic.png
    packaging/branding/tea-studies/tea-02-glass.png
    packaging/branding/tea-studies/tea-03-porcelain.png
    packaging/branding/tea-studies/blueberry.png)
qt_add_resources(betterflash application_fonts PREFIX /fonts BASE packaging/fonts
    FILES packaging/fonts/IBMPlexMono-Regular.ttf packaging/fonts/IBMPlexMono-Bold.ttf
    packaging/fonts/IBMPlexMono-Italic.ttf packaging/fonts/IBMPlexMono-BoldItalic.ttf)
file(GLOB LICENSE_NOTICES CONFIGURE_DEPENDS packaging/licenses/*.txt)
qt_add_resources(betterflash license_notices PREFIX /licenses BASE packaging/licenses FILES ${LICENSE_NOTICES})
file(GLOB_RECURSE QML_SOURCES CONFIGURE_DEPENDS qml/*.qml qml/*.js)
foreach(qml_file IN LISTS QML_SOURCES)
    file(RELATIVE_PATH qml_alias "${CMAKE_CURRENT_SOURCE_DIR}/qml" "${qml_file}")
    set_source_files_properties("${qml_file}" PROPERTIES QT_RESOURCE_ALIAS "${qml_alias}")
endforeach()
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(betterflash URI BetterFlash VERSION 1.0 QML_FILES ${QML_SOURCES}
    NO_CACHEGEN)
target_link_libraries(betterflash PRIVATE betterflash_core betterflash_voice betterflash_render
    betterflash_integrations betterflash_search Qt6::QuickControls2)
set_target_properties(betterflash PROPERTIES
    BUILD_RPATH "${BETTERFLASH_ONNXRUNTIME_ROOT}/lib"
    INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
target_compile_definitions(betterflash PRIVATE BETTERFLASH_VERSION="${BETTERFLASH_VERSION}")
target_compile_options(betterflash PRIVATE -Wall -Wextra -Wpedantic)
foreach(target betterflash_core betterflash_voice betterflash_render betterflash_integrations betterflash_search)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
endforeach()

if(ANDROID)
    include(FetchContent)
    FetchContent_Declare(betterflash_vosk
        URL "https://repo.maven.apache.org/maven2/com/alphacephei/vosk-android/0.3.75/vosk-android-0.3.75.aar"
        DOWNLOAD_NAME "vosk-android-0.3.75.zip"
        URL_HASH SHA256=ab2f8b91ac8051561aa325546b35fed9a68b36b8121bac5c6fb927525c4adfad
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(betterflash_vosk)
    file(GLOB BETTERFLASH_ANDROID_OPENMP_RUNTIMES
        "${CMAKE_ANDROID_NDK}/toolchains/llvm/prebuilt/*/lib/clang/*/lib/linux/aarch64/libomp.so")
    list(LENGTH BETTERFLASH_ANDROID_OPENMP_RUNTIMES BETTERFLASH_ANDROID_OPENMP_COUNT)
    if(NOT BETTERFLASH_ANDROID_OPENMP_COUNT EQUAL 1)
        message(FATAL_ERROR "Expected one arm64 OpenMP runtime in NDK ${CMAKE_ANDROID_NDK}, found ${BETTERFLASH_ANDROID_OPENMP_COUNT}. Install NDK 27.2.12479018 for Android CPU inference.")
    endif()
    foreach(library libcrypto_3.so libssl_3.so)
        if(NOT EXISTS "${BETTERFLASH_ANDROID_OPENSSL_LIB_DIR}/${library}")
            message(FATAL_ERROR "Android HTTPS requires ${library}. Set BETTERFLASH_ANDROID_OPENSSL_LIB_DIR to the matching arm64 OpenSSL 3 directory; see docs/android-setup.md.")
        endif()
    endforeach()
    set_property(TARGET betterflash APPEND PROPERTY QT_ANDROID_EXTRA_LIBS
        "${BETTERFLASH_ANDROID_OPENSSL_LIB_DIR}/libcrypto_3.so"
        "${BETTERFLASH_ANDROID_OPENSSL_LIB_DIR}/libssl_3.so"
        "${betterflash_vosk_SOURCE_DIR}/jni/arm64-v8a/libvosk.so"
        ${BETTERFLASH_ANDROID_OPENMP_RUNTIMES}
        "${BETTERFLASH_ONNXRUNTIME_LIBRARY}")
    set_property(TARGET betterflash PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android")
    set_property(TARGET betterflash PROPERTY QT_ANDROID_PACKAGE_NAME "org.betterflash.app")
    set_property(TARGET betterflash PROPERTY QT_ANDROID_VERSION_NAME "${BETTERFLASH_VERSION}")
    set(BETTERFLASH_ANDROID_VERSION_CODE 16 CACHE STRING "Increasing Android release number")
    if(NOT BETTERFLASH_ANDROID_VERSION_CODE MATCHES "^[1-9][0-9]*$" OR BETTERFLASH_ANDROID_VERSION_CODE GREATER 2100000000)
        message(FATAL_ERROR "Set BETTERFLASH_ANDROID_VERSION_CODE to an integer from 1 to 2100000000.")
    endif()
    set_property(TARGET betterflash PROPERTY QT_ANDROID_VERSION_CODE "${BETTERFLASH_ANDROID_VERSION_CODE}")
    set_property(TARGET betterflash PROPERTY QT_ANDROID_MIN_SDK_VERSION 28)
    set_property(TARGET betterflash PROPERTY QT_ANDROID_COMPILE_SDK_VERSION 36)
    set_property(TARGET betterflash PROPERTY QT_ANDROID_SDK_BUILD_TOOLS_REVISION "36.0.0")
    set_property(TARGET betterflash PROPERTY QT_ANDROID_TARGET_SDK_VERSION 36)
endif()

install(TARGETS betterflash
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
if(NOT ANDROID AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
    install(PROGRAMS "${BETTERFLASH_WHISPER_RUNTIME}" DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
if(ANDROID)
    install(FILES "${BETTERFLASH_ONNXRUNTIME_LIBRARY}" DESTINATION ${CMAKE_INSTALL_LIBDIR})
else()
    install(DIRECTORY "${BETTERFLASH_ONNXRUNTIME_ROOT}/lib/"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}
        FILES_MATCHING PATTERN "libonnxruntime.so*")
endif()
install(FILES packaging/org.betterflash.BetterFlash.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
foreach(icon_size IN LISTS BETTERFLASH_ICON_SIZES)
    install(FILES "packaging/icons/${icon_size}x${icon_size}/betterflash.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${icon_size}x${icon_size}/apps")
endforeach()
install(FILES ${LICENSE_NOTICES} THIRD_PARTY.md DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/betterflash)

include(CTest)
if(BUILD_TESTING AND NOT ANDROID)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/verification/GuiSweep.cpp")
        target_sources(betterflash PRIVATE src/verification/GuiSweep.cpp src/verification/GuiSweep.h
            src/verification/QueueDesignCapture.cpp src/verification/QueueDesignCapture.h
            src/verification/ReviewControlCapture.cpp src/verification/ReviewControlCapture.h)
        target_link_libraries(betterflash PRIVATE Qt6::Test)
        target_compile_definitions(betterflash PRIVATE BETTERFLASH_GUI_SWEEP)
        add_test(NAME gui COMMAND "${CMAKE_COMMAND}"
            "-DBETTERFLASH_EXECUTABLE=$<TARGET_FILE:betterflash>"
            "-DBETTERFLASH_ARTIFACT_DIR=${CMAKE_CURRENT_BINARY_DIR}/artifacts/gui"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GuiSweep.cmake")
        add_test(NAME gui-utc14 COMMAND "${CMAKE_COMMAND}"
            "-DBETTERFLASH_EXECUTABLE=$<TARGET_FILE:betterflash>"
            "-DBETTERFLASH_ARTIFACT_DIR=${CMAKE_CURRENT_BINARY_DIR}/artifacts/gui-utc14"
            "-DBETTERFLASH_SWEEP_TIMEZONE=Pacific/Kiritimati"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GuiSweep.cmake")
        add_test(NAME gui-local-only COMMAND "${CMAKE_COMMAND}"
            "-DBETTERFLASH_EXECUTABLE=$<TARGET_FILE:betterflash>"
            "-DBETTERFLASH_ARTIFACT_DIR=${CMAKE_CURRENT_BINARY_DIR}/artifacts/gui-local-only"
            "-DBETTERFLASH_GUI_CASE=local-only"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GuiSweep.cmake")
        add_test(NAME gui-sync COMMAND "${CMAKE_COMMAND}"
            "-DBETTERFLASH_EXECUTABLE=$<TARGET_FILE:betterflash>"
            "-DBETTERFLASH_ARTIFACT_DIR=${CMAKE_CURRENT_BINARY_DIR}/artifacts/gui-sync"
            -DBETTERFLASH_GUI_CASE=sync
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GuiSweep.cmake")
        add_test(NAME gui-partial COMMAND "${CMAKE_COMMAND}"
            "-DBETTERFLASH_EXECUTABLE=$<TARGET_FILE:betterflash>"
            "-DBETTERFLASH_ARTIFACT_DIR=${CMAKE_CURRENT_BINARY_DIR}/artifacts/gui-partial"
            -DBETTERFLASH_GUI_CASE=partial
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GuiSweep.cmake")
        set_tests_properties(gui gui-utc14 gui-local-only gui-sync gui-partial PROPERTIES TIMEOUT 200)
    endif()
    foreach(test_name core voice search)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/${test_name}_test.cpp")
            qt_add_executable(${test_name}_test "tests/${test_name}_test.cpp")
            target_link_libraries(${test_name}_test PRIVATE betterflash_${test_name} Qt6::Test)
            add_test(NAME ${test_name} COMMAND ${test_name}_test)
            set_tests_properties(${test_name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        endif()
    endforeach()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/due_refresh_test.cpp")
        qt_add_executable(due_refresh_test tests/due_refresh_test.cpp)
        target_link_libraries(due_refresh_test PRIVATE betterflash_core Qt6::Test)
        add_test(NAME due-refresh COMMAND due_refresh_test)
        set_tests_properties(due-refresh PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/local_only_test.cpp")
        qt_add_executable(local_only_test tests/local_only_test.cpp)
        target_link_libraries(local_only_test PRIVATE betterflash_core Qt6::Test)
        add_test(NAME local-only COMMAND local_only_test)
        set_tests_properties(local-only PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
    qt_add_executable(collection_resilience_test tests/collection_resilience_test.cpp)
    target_link_libraries(collection_resilience_test PRIVATE betterflash_core Qt6::Test)
    add_test(NAME collection-resilience COMMAND collection_resilience_test)
    set_tests_properties(collection-resilience PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/render_test.cpp")
        qt_add_executable(render_test tests/render_test.cpp)
        target_link_libraries(render_test PRIVATE betterflash_render Qt6::Test)
        add_test(NAME render COMMAND render_test)
        set_tests_properties(render PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration_test.cpp")
        qt_add_executable(integration_test tests/integration_test.cpp)
        target_link_libraries(integration_test PRIVATE betterflash_integrations Qt6::Test)
        target_compile_definitions(integration_test PRIVATE BETTERFLASH_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME integrations COMMAND integration_test)
        set_tests_properties(integrations PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PYTHONDONTWRITEBYTECODE=1")
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/provider_test.cpp")
        qt_add_executable(provider_test tests/provider_test.cpp)
        target_link_libraries(provider_test PRIVATE betterflash_integrations Qt6::Test)
        add_test(NAME providers COMMAND provider_test)
        set_tests_properties(providers PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
    qt_add_executable(api_key_transfer_test tests/api_key_transfer_test.cpp)
    target_link_libraries(api_key_transfer_test PRIVATE betterflash_integrations Qt6::Test)
    add_test(NAME api-key-transfer COMMAND api_key_transfer_test)
    qt_add_executable(usb_key_protocol_test tests/usb_key_protocol_test.cpp)
    target_link_libraries(usb_key_protocol_test PRIVATE betterflash_integrations Qt6::Test)
    add_test(NAME usb-key-protocol COMMAND usb_key_protocol_test)
    set_tests_properties(usb-key-protocol PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    qt_add_executable(usb_key_tls_test tests/usb_key_tls_test.cpp)
    target_link_libraries(usb_key_tls_test PRIVATE betterflash_integrations Qt6::Test)
    add_test(NAME usb-key-tls COMMAND usb_key_tls_test)
    qt_add_executable(local_only_outbound_test tests/local_only_outbound_test.cpp)
    target_link_libraries(local_only_outbound_test PRIVATE betterflash_voice betterflash_search betterflash_integrations Qt6::Test)
    add_test(NAME local-only-outbound COMMAND local_only_outbound_test)
    set_tests_properties(local-only-outbound PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_test(NAME sync-server COMMAND "${Python3_EXECUTABLE}" -W error::ResourceWarning
        -m unittest discover -s "${CMAKE_CURRENT_SOURCE_DIR}/server/tests")
    set_tests_properties(sync-server PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
endif()
