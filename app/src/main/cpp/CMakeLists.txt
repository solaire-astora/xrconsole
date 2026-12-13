cmake_minimum_required(VERSION 3.22)
project(xrconsole C CXX)

get_filename_component(REPO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)

# libchiaki and everything it needs (OpenSSL, curl, json-c, miniupnpc, nanopb, jerasure,
# gf-complete) are linked from static libraries committed under third_party/prebuilt/<abi>.
# Building them needs Python (protoc + nanopb), Perl and make (OpenSSL) and downloads from
# openssl.org / GitHub, none of which the Vibe Lab build service allows; so they are built on a
# developer machine with tools/build_deps.sh, which configures this file with
# XRCONSOLE_DEPS_FROM_SOURCE=ON. The normal (Gradle) build only compiles the app below.
option(XRCONSOLE_DEPS_FROM_SOURCE "Build libchiaki and its dependencies from third_party/chiaki-ng (tools/build_deps.sh)" OFF)

if(XRCONSOLE_DEPS_FROM_SOURCE)
    set(CHIAKI_NG_DIR "${REPO_DIR}/third_party/chiaki-ng")
    if(NOT EXISTS "${CHIAKI_NG_DIR}/lib/CMakeLists.txt")
        message(FATAL_ERROR "chiaki-ng not found at ${CHIAKI_NG_DIR}; run tools/setup.sh")
    endif()

    # Mirrors the order in chiaki-ng's top-level CMakeLists.txt for its own Android build
    # (OpenSSL / json-c / miniupnpc as external projects, curl from the submodule), but only
    # builds the library, not chiaki-ng's Java/JNI app.
    set(CHIAKI_ENABLE_ANDROID ON)          # skips the libevent lookup in lib/
    set(CHIAKI_IS_SWITCH OFF)
    set(CHIAKI_ENABLE_TESTS OFF)
    set(CHIAKI_ENABLE_FFMPEG_DECODER OFF)  # we decode with MediaCodec
    set(CHIAKI_ENABLE_PI_DECODER OFF)
    set(CHIAKI_ENABLE_STEAM_SHORTCUT OFF)
    set(CHIAKI_LIB_ENABLE_OPUS OFF)        # Opus is decoded with MediaCodec too
    set(CHIAKI_LIB_ENABLE_MBEDTLS OFF)
    set(CHIAKI_LIB_OPENSSL_EXTERNAL_PROJECT ON)
    set(CHIAKI_LIB_JSONC_EXTERNAL_PROJECT ON)
    set(CHIAKI_LIB_MINIUPNPC_EXTERNAL_PROJECT ON)
    set(CHIAKI_USE_SYSTEM_JERASURE OFF)
    set(CHIAKI_USE_SYSTEM_NANOPB OFF)
    set(CHIAKI_USE_SYSTEM_CURL OFF)
    set(CHIAKI_VERSION_MAJOR 1)
    set(CHIAKI_VERSION_MINOR 10)
    set(CHIAKI_VERSION_PATCH 1)
    set(CHIAKI_VERSION ${CHIAKI_VERSION_MAJOR}.${CHIAKI_VERSION_MINOR}.${CHIAKI_VERSION_PATCH})

    list(APPEND CMAKE_MODULE_PATH "${CHIAKI_NG_DIR}/cmake")
    find_package(PythonInterp 3 REQUIRED)
    include(OpenSSLExternalProject)
    # libchiaki's PSN code (holepunch) talks HTTPS through this curl + OpenSSL, which has no CA
    # store on Android. Every curl handle defaults to this file, which PrepareCaBundle()
    # (psn_auth.cpp) writes from the system certificates into the app's internal files dir
    # (/data/data/<package>/files is that dir for the device owner). SSL_CERT_FILE alone did not
    # reach OpenSSL in the app. Rebuild the prebuilt libraries if the package name changes.
    set(CURL_CA_BUNDLE "/data/data/dev.xrconsole/files/cacert.pem" CACHE STRING "" FORCE)
    set(CURL_CA_PATH "none" CACHE STRING "" FORCE)
    set(CURL_CA_FALLBACK OFF CACHE BOOL "" FORCE)
    add_subdirectory("${CHIAKI_NG_DIR}/third-party" "${CMAKE_CURRENT_BINARY_DIR}/chiaki-third-party")
    add_definitions(-DCHIAKI_VERSION_MAJOR=${CHIAKI_VERSION_MAJOR} -DCHIAKI_VERSION_MINOR=${CHIAKI_VERSION_MINOR}
            -DCHIAKI_VERSION_PATCH=${CHIAKI_VERSION_PATCH} -DCHIAKI_VERSION=\"${CHIAKI_VERSION}\")
    include(JsoncExternalProject)
    include(MiniupnpcExternalProject)
    add_subdirectory("${CHIAKI_NG_DIR}/lib" "${CMAKE_CURRENT_BINARY_DIR}/chiaki-lib")
    return()  # tools/build_deps.sh builds chiaki-lib + libcurl_static and copies the results
endif()

# ---------------------------------------------------------------------------
# Prebuilt libchiaki + dependencies
# ---------------------------------------------------------------------------
set(DEPS_DIR "${REPO_DIR}/third_party/prebuilt/${ANDROID_ABI}")
if(NOT EXISTS "${DEPS_DIR}/lib/libchiaki.a")
    message(FATAL_ERROR "No prebuilt libchiaki for ${ANDROID_ABI} in ${DEPS_DIR}; run tools/build_deps.sh")
endif()
add_library(chiaki_deps INTERFACE)
target_include_directories(chiaki_deps INTERFACE "${DEPS_DIR}/include")
target_compile_definitions(chiaki_deps INTERFACE CURL_STATICLIB)
target_link_libraries(chiaki_deps INTERFACE
        "${DEPS_DIR}/lib/libchiaki.a"
        "${DEPS_DIR}/lib/libcurl.a"
        "${DEPS_DIR}/lib/libjson-c.a"
        "${DEPS_DIR}/lib/libminiupnpc.a"
        "${DEPS_DIR}/lib/libprotobuf-nanopb.a"
        "${DEPS_DIR}/lib/libjerasure.a"
        "${DEPS_DIR}/lib/libgf_complete.a"
        "${DEPS_DIR}/lib/libssl.a"
        "${DEPS_DIR}/lib/libcrypto.a"
        z m atomic)

# ---------------------------------------------------------------------------
# App
# ---------------------------------------------------------------------------
add_library(native_app_glue STATIC "${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c")
target_include_directories(native_app_glue PUBLIC "${ANDROID_NDK}/sources/android/native_app_glue")

find_package(OpenXR REQUIRED CONFIG)   # prefab, from org.khronos.openxr:openxr_loader_for_android

add_library(xrconsole SHARED
        main.cpp
        xr_app.cpp
        status_screen.cpp
        stream_client.cpp
        video_decoder.cpp
        audio_player.cpp
        gamepad.cpp
        config.cpp
        wifi_lock.cpp
        test_video.cpp
        jni_bridge.cpp
        psn_auth.cpp
        screen_control.cpp)
target_compile_features(xrconsole PRIVATE cxx_std_17)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
# {XR_TYPE_...} struct init is the usual OpenXR idiom.
target_compile_options(xrconsole PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_compile_definitions(xrconsole PRIVATE XR_USE_PLATFORM_ANDROID XR_USE_GRAPHICS_API_OPENGL_ES)
target_link_libraries(xrconsole PRIVATE
        native_app_glue chiaki_deps OpenXR::openxr_loader
        Threads::Threads android log EGL GLESv3 mediandk aaudio)
# Keep ANativeActivity_onCreate exported from the static glue.
target_link_options(xrconsole PRIVATE "-u" "ANativeActivity_onCreate")
