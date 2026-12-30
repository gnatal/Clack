cmake_minimum_required(VERSION 3.24)
project(clack VERSION 0.1.0 LANGUAGES C)
# Part 22: the updater compares against this; About shows it.
add_compile_definitions(CLACK_VERSION_STRING="${PROJECT_VERSION}")
# Part 22: libclack_client is a shared library built from the static ones.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(APPLE)
    enable_language(OBJC)
endif()

# ---------------------------------------------------------------------------
# Build profiles
#   Debug   : -O0 -g + AddressSanitizer + UndefinedBehaviorSanitizer (default)
#   Release : -O2 + hardening flags, no sanitizers
# Strict warnings are mandatory in every profile (see CLAUDE.md §1).
# ---------------------------------------------------------------------------
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(CLACK_SANITIZE "Enable ASan + UBSan (on by default for Debug)" ON)
# Part 13: self-hosting builds. SERVER_ONLY skips the desktop client (no SDL,
# Opus or fonts needed); STATIC links clack_server as one static binary
# (meant for a musl toolchain, e.g. Alpine; see CMakePresets.json).
option(CLACK_SERVER_ONLY "Build only clack_server and its tests" OFF)
# The desktop client without the hub: for machines that only connect to a
# hub running elsewhere (no server tests, no clack_server binary).
option(CLACK_CLIENT_ONLY "Build only the clack desktop client and its tests" OFF)
if(CLACK_SERVER_ONLY AND CLACK_CLIENT_ONLY)
    message(FATAL_ERROR "CLACK_SERVER_ONLY and CLACK_CLIENT_ONLY cannot both be ON")
endif()
option(CLACK_STATIC "Link clack_server and clack_export statically (musl)" OFF)
if(CLACK_STATIC)
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
    set(OPENSSL_USE_STATIC_LIBS TRUE)
    set(PKG_CONFIG_ARGN --static)
endif()

if(MSVC)
    set(CLACK_WARNINGS /W4 /WX /wd4100 /wd4201 /wd4996)
else()
    set(CLACK_WARNINGS
        -Wall -Wextra -Werror -Wshadow -Wconversion -Wswitch
        -Wstrict-prototypes -Wmissing-prototypes -Wformat=2
    )
endif()

set(CLACK_SANITIZERS -fsanitize=address,undefined -fno-omit-frame-pointer
                     -fno-sanitize-recover=undefined)

# Part 17 / Part 20: Windows builds support MinGW-w64 GCC (x86_64/ARM64) and
# optional MSVC. MinGW has no ASan/UBSan runtime.
if(WIN32 AND CLACK_SANITIZE)
    message(STATUS "Building Windows without sanitizers")
    set(CLACK_SANITIZE OFF)
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND CLACK_SANITIZE)
    add_compile_options(${CLACK_SANITIZERS})
    add_link_options(-fsanitize=address,undefined)
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_options(-fstack-protector-strong)
    # Distribution builds (Flatpak, rpm) may pass their own level already.
    if(NOT CMAKE_C_FLAGS MATCHES "_FORTIFY_SOURCE")
        add_compile_options(-D_FORTIFY_SOURCE=2)
    endif()
endif()

# Every first-party target gets the strict warning set through this helper.
function(clack_strict target)
    target_compile_options(${target} PRIVATE ${CLACK_WARNINGS})
    # POSIX APIs (pthreads, sockets, localtime_r, clock_gettime).
    target_compile_definitions(${target} PRIVATE _POSIX_C_SOURCE=200809L _DARWIN_C_SOURCE)
    if(WIN32)
        # C99 printf (%zu) from MinGW's stdio, Windows 10 APIs (WSAPoll,
        # GetTickCount64), and no min/max macros from <windows.h>.
        target_compile_definitions(${target} PRIVATE
            __USE_MINGW_ANSI_STDIO=1 _WIN32_WINNT=0x0A00 WINVER=0x0A00 WIN32_LEAN_AND_MEAN NOMINMAX)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# Dependencies
# ---------------------------------------------------------------------------
find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)
# CMake < 4.1 names the imported target SQLite::SQLite3; 4.1+ SQLite3::SQLite3.
if(NOT TARGET SQLite3::SQLite3 AND TARGET SQLite::SQLite3)
    add_library(SQLite3::SQLite3 ALIAS SQLite::SQLite3)
endif()
if(NOT CLACK_SERVER_ONLY)
    find_package(SDL3 CONFIG REQUIRED)
    find_package(SDL3_ttf CONFIG REQUIRED)
endif()
find_package(PkgConfig REQUIRED)
pkg_check_modules(SODIUM REQUIRED IMPORTED_TARGET libsodium)
# Imported targets make third-party headers SYSTEM includes, so they cannot
# trip -Werror in our code.
if(NOT CLACK_CLIENT_ONLY)
    # The hub re-encodes avatars, which clients always upload as PNG.
    pkg_check_modules(PNG REQUIRED IMPORTED_TARGET libpng)
endif()
if(NOT CLACK_SERVER_ONLY)
    # FFmpeg decodes images, audio and video (Part 3), in the client only.
    pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
        libavformat libavcodec libavutil libswscale libswresample)
    pkg_check_modules(OPUS REQUIRED IMPORTED_TARGET opus)
endif()
# OpenSSL: HTTPS link unfurling (Part 12) and native TLS 1.3 (Part 13).
# Without it the hub and client build, but TLS reports ERR_UNAVAILABLE.
if(CLACK_SERVER_ONLY)
    find_package(OpenSSL REQUIRED)  # A self-hosted server should offer TLS.
else()
    find_package(OpenSSL QUIET)
endif()

# libxml2: XML parsing and canonicalization for SAML sign-in on the hub.
# Without it (or without OpenSSL) the hub builds, but refuses protocol = "saml".
option(CLACK_WITH_SAML "SAML 2.0 sign-in on the hub (needs libxml2 and OpenSSL)" ON)
option(CLACK_REQUIRE_SAML "Fail the build when libxml2 or OpenSSL is missing" OFF)
set(CLACK_SAML OFF)
if(CLACK_WITH_SAML AND NOT CLACK_CLIENT_ONLY)
    pkg_check_modules(LIBXML2 IMPORTED_TARGET libxml-2.0>=2.9.0)
    if(LIBXML2_FOUND AND OpenSSL_FOUND)
        set(CLACK_SAML ON)
    elseif(CLACK_REQUIRE_SAML)
        message(FATAL_ERROR "libxml2 or OpenSSL not found (CLACK_REQUIRE_SAML=ON)")
    else()
        message(STATUS "libxml2 or OpenSSL not found: clack_server builds without SAML sign-in")
    endif()
endif()

# ---------------------------------------------------------------------------
# Libraries (one per module, mirroring the dependency rules in CLAUDE.md §2)
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# Platform layer (Part 17): sockets, files, paths, time, helper processes
# and idle time behind one small API per concern, so no other module
# includes a POSIX- or Win32-only header. Depends on core only.
# ---------------------------------------------------------------------------
if(APPLE OR CMAKE_SYSTEM_NAME MATCHES "BSD")
    set(CLACK_POLLER_BACKENDS kqueue poll)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CLACK_POLLER_BACKENDS epoll poll)
else()
    set(CLACK_POLLER_BACKENDS poll)
endif()
list(GET CLACK_POLLER_BACKENDS 0 CLACK_POLLER_BACKEND)
message(STATUS "Hub poller backend: ${CLACK_POLLER_BACKEND}")
set(CLACK_POLLER_COMMON src/platform/plat_poller_table.c src/platform/plat_pollset.c)

if(WIN32)
    set(CLACK_PLATFORM_OS_SRC src/platform/plat_acl_win.c src/platform/plat_reload_win.c)
else()
    set(CLACK_PLATFORM_OS_SRC src/platform/plat_reload_none.c)
endif()
add_library(clack_platform STATIC
    src/platform/plat_net.c
    src/platform/plat_udp.c
    ${CLACK_POLLER_COMMON}
    src/platform/plat_poller_${CLACK_POLLER_BACKEND}.c
    src/platform/plat_fs.c
    src/platform/plat_paths.c
    src/platform/plat_proc.c
    src/platform/plat_time.c
    src/platform/plat_mem.c
    src/platform/plat_dl.c
    ${CLACK_PLATFORM_OS_SRC}
)
target_link_libraries(clack_platform PUBLIC clack_core ${CMAKE_DL_LIBS})
if(WIN32)
    # psapi: GetProcessMemoryInfo (Part 22 benchmarks).
    target_link_libraries(clack_platform PUBLIC ws2_32 advapi32 psapi)
endif()
clack_strict(clack_platform)

# Folder permissions and --reload, on Windows only.
function(clack_windows_server_tests)
    if(WIN32)
        add_executable(test_server_win tests/integration/test_server_win.c)
        target_include_directories(test_server_win PRIVATE tests)
        target_link_libraries(test_server_win PRIVATE clack_platform)
        target_compile_definitions(test_server_win PRIVATE CLACK_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
        clack_strict(test_server_win)
        add_test(NAME test_server_win COMMAND test_server_win)
    endif()
endfunction()

function(clack_poller_tests)
    foreach(backend ${CLACK_POLLER_BACKENDS})
        set(name test_poller_${backend})
        add_executable(${name} tests/unit/test_poller.c src/platform/plat_net.c
            ${CLACK_POLLER_COMMON} src/platform/plat_poller_${backend}.c)
        target_include_directories(${name} PRIVATE tests)
        target_link_libraries(${name} PRIVATE clack_core)
        if(WIN32)
            target_link_libraries(${name} PRIVATE ws2_32)
        endif()
        clack_strict(${name})
        add_test(NAME ${name} COMMAND ${name})
    endforeach()
endfunction()

# Fuzz targets (Part 3, server targets todo §6): each source gets a replay
# driver that ctest runs over tests/fixtures/<dir>; -DCLACK_FUZZ=ON also
# builds the libFuzzer binary (needs an LLVM clang with -fsanitize=fuzzer).
option(CLACK_FUZZ "Build libFuzzer targets" OFF)

function(clack_fuzz name source)
    add_executable(${name}_replay ${source} tests/fuzz/replay_main.c)
    target_include_directories(${name}_replay PRIVATE tests)
    target_link_libraries(${name}_replay PRIVATE ${ARGN})
    clack_strict(${name}_replay)
    if(CLACK_FUZZ)
        add_executable(${name} ${source})
        target_include_directories(${name} PRIVATE tests)
        target_link_libraries(${name} PRIVATE ${ARGN})
        target_compile_options(${name} PRIVATE -fsanitize=fuzzer)
        target_link_options(${name} PRIVATE -fsanitize=fuzzer)
        clack_strict(${name})
    endif()
endfunction()

function(clack_server_fuzz_tests)
    clack_fuzz(fuzz_server_config tests/fuzz/fuzz_server_config.c clack_hub)
    clack_fuzz(fuzz_scim          tests/fuzz/fuzz_scim.c          clack_hub)
    clack_fuzz(fuzz_card          tests/fuzz/fuzz_card.c          clack_hub)
    add_test(NAME fuzz_card_replay COMMAND fuzz_card_replay ${CMAKE_SOURCE_DIR}/tests/fixtures/card)
    clack_fuzz(fuzz_segment_log   tests/fuzz/fuzz_segment_log.c   clack_hub)
    clack_fuzz(fuzz_avatar        tests/fuzz/fuzz_avatar.c        clack_avatar)
    add_test(NAME fuzz_server_config_replay COMMAND fuzz_server_config_replay
        ${CMAKE_SOURCE_DIR}/tests/fixtures/server_config ${CMAKE_SOURCE_DIR}/deploy/clack-server.toml.example)
    add_test(NAME fuzz_avatar_replay      COMMAND fuzz_avatar_replay      ${CMAKE_SOURCE_DIR}/tests/fixtures/media)
    add_test(NAME fuzz_scim_replay        COMMAND fuzz_scim_replay        ${CMAKE_SOURCE_DIR}/tests/fixtures/scim)
    add_test(NAME fuzz_segment_log_replay COMMAND fuzz_segment_log_replay ${CMAKE_SOURCE_DIR}/tests/fixtures/segment_log)
    set_tests_properties(fuzz_scim_replay fuzz_segment_log_replay PROPERTIES TIMEOUT 300)
endfunction()

function(clack_saml_tests)
    if(NOT CLACK_SAML)
        return()
    endif()
    add_executable(test_saml_response tests/unit/test_saml_response.c)
    target_include_directories(test_saml_response PRIVATE tests)
    target_link_libraries(test_saml_response PRIVATE clack_hub PkgConfig::LIBXML2 OpenSSL::Crypto)
    target_compile_definitions(test_saml_response PRIVATE CLACK_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
    clack_strict(test_saml_response)
    add_test(NAME test_saml_response COMMAND test_saml_response)
    clack_fuzz(fuzz_saml tests/fuzz/fuzz_saml.c clack_hub PkgConfig::LIBXML2)
    add_test(NAME fuzz_saml_replay COMMAND fuzz_saml_replay ${CMAKE_SOURCE_DIR}/tests/fixtures/saml)
endfunction()

add_library(clack_core STATIC
    src/core/arena.c
    src/core/attachment.c
    src/core/avatar_crop.c
    src/core/bigbuf.c
    src/core/grow.c
    src/core/i18n.c
    src/core/calendar.c
    src/core/crc32.c
    src/core/err.c
    src/core/log.c
    src/core/profile.c
    src/core/qr.c
    src/core/queue.c
    src/core/ringbuf.c
    src/core/slab_ring.c
    src/core/str.c
    src/core/unicode.c
    src/core/emoji_data.c
    src/core/json.c
    src/core/card.c
)
target_include_directories(clack_core PUBLIC src)
target_link_libraries(clack_core PUBLIC Threads::Threads)
clack_strict(clack_core)

add_library(clack_crypto STATIC src/crypto/crypto.c src/crypto/auth.c src/crypto/update_manifest.c src/crypto/media_crypto.c src/crypto/e2ee.c
    src/crypto/sender_keys.c src/crypto/page_cipher.c src/crypto/replay_set.c src/crypto/totp.c src/crypto/device_link.c
    src/crypto/doc_keys.c src/crypto/oidc_jwt.c src/crypto/report_seal.c src/crypto/bot_auth.c)
target_link_libraries(clack_crypto PUBLIC clack_core PRIVATE PkgConfig::SODIUM)
if(OpenSSL_FOUND)
    # HMAC-SHA1 for TOTP (Part 15): libsodium has no SHA-1.
    target_link_libraries(clack_crypto PRIVATE OpenSSL::Crypto)
    target_compile_definitions(clack_crypto PRIVATE CLACK_HAVE_OPENSSL=1)
endif()
clack_strict(clack_crypto)

# OS keychain for session tokens (Part 5, Part 17). Client only: the hub
# never holds a user's token. macOS Keychain, Windows Credential Manager, or
# the Linux Secret Service through libsecret; without one a stub reports
# ERR_UNAVAILABLE and tokens are kept in memory only.
option(CLACK_REQUIRE_KEYCHAIN "Fail the Linux build when libsecret is missing" OFF)
if(NOT APPLE AND NOT WIN32 AND NOT CLACK_SERVER_ONLY)
    pkg_check_modules(LIBSECRET IMPORTED_TARGET libsecret-1>=0.19)
    # GIO (a libsecret dependency) also answers the desktop idle-time query.
    pkg_check_modules(GIO IMPORTED_TARGET gio-unix-2.0)
    # Screen sharing: headers only, the library is loaded on first use.
    pkg_check_modules(PIPEWIRE IMPORTED_TARGET libpipewire-0.3>=0.3.40)
    if(NOT GIO_FOUND OR NOT PIPEWIRE_FOUND)
        message(STATUS "gio-2.0 or libpipewire-0.3 not found: this build cannot share the screen")
    endif()
    if(CLACK_REQUIRE_KEYCHAIN AND NOT LIBSECRET_FOUND)
        message(FATAL_ERROR "libsecret-1 >= 0.19 not found (CLACK_REQUIRE_KEYCHAIN=ON)")
    endif()
endif()
if(APPLE)
    add_library(clack_keychain STATIC src/crypto/keychain_macos.c)
    target_link_libraries(clack_keychain PUBLIC clack_core "-framework Security" "-framework CoreFoundation")
elseif(WIN32)
    add_library(clack_keychain STATIC src/crypto/keychain_win32.c)
    target_link_libraries(clack_keychain PUBLIC clack_core advapi32)
elseif(LIBSECRET_FOUND)
    add_library(clack_keychain STATIC src/crypto/keychain_linux.c)
    target_link_libraries(clack_keychain PUBLIC clack_core PRIVATE PkgConfig::LIBSECRET)
else()
    message(STATUS "libsecret not found: sessions will not persist across restarts on this build")
    add_library(clack_keychain STATIC src/crypto/keychain_none.c)
    target_link_libraries(clack_keychain PUBLIC clack_core)
endif()
clack_strict(clack_keychain)

# System idle time (Part 15/17): desktop client only.
if(NOT CLACK_SERVER_ONLY)
    # Part 22: screen-reader bridge (NSAccessibility / UI Automation / AT-SPI2).
    if(APPLE)
        set(CLACK_A11Y_SRC src/platform/plat_a11y_macos.m)
    elseif(WIN32)
        set(CLACK_A11Y_SRC src/platform/plat_a11y_win.c)
    elseif(UNIX)
        set(CLACK_A11Y_SRC src/platform/plat_a11y_linux.c)
    else()
        set(CLACK_A11Y_SRC src/platform/plat_a11y_none.c)
    endif()
    if(UNIX AND NOT APPLE)
        set(CLACK_IDLE_WAYLAND_SRC src/platform/plat_idle_wayland.c)
    endif()
    if(WIN32)
        set(CLACK_TOAST_WIN_SRC src/platform/plat_toast_win.c)
    endif()
    add_library(clack_platform_desktop STATIC src/platform/plat_idle.c src/platform/plat_url_scheme.c
        src/platform/plat_toast_xml.c ${CLACK_TOAST_WIN_SRC} ${CLACK_IDLE_WAYLAND_SRC} ${CLACK_A11Y_SRC})
    target_link_libraries(clack_platform_desktop PUBLIC clack_core clack_platform)
    if(APPLE)
        target_link_libraries(clack_platform_desktop PRIVATE "-framework ApplicationServices" "-framework AppKit")
    elseif(WIN32)
        target_link_libraries(clack_platform_desktop PRIVATE user32 advapi32 ole32 oleaut32 runtimeobject)
    else()
        target_link_libraries(clack_platform_desktop PRIVATE ${CMAKE_DL_LIBS})
        if(GIO_FOUND)
            target_link_libraries(clack_platform_desktop PRIVATE PkgConfig::GIO)
            target_compile_definitions(clack_platform_desktop PRIVATE CLACK_HAVE_GIO=1)
        endif()
    endif()
    clack_strict(clack_platform_desktop)
endif()

add_library(clack_net STATIC
    src/net/protocol.c
    src/net/protocol_v14.c
    src/net/protocol_v15.c
    src/net/protocol_v17.c
    src/net/protocol_v19.c
    src/net/protocol_v20.c
    src/net/fed.c
    src/net/link.c
    src/net/tls.c
    src/net/transport.c
    src/net/transport_v14.c
    src/net/transport_v15.c
    src/net/transport_v19.c
    src/net/transport_v20.c
    src/net/transfer.c
    src/net/jitter.c
    src/net/http_client.c
    src/net/sso_flow.c
    src/net/sso_callback.c
    src/net/updater.c
    src/net/push_payload.c
    src/net/unfurl.c
    src/net/translate.c
)
target_link_libraries(clack_net PUBLIC clack_core clack_crypto clack_platform)
# Part 22: offline Ed25519 release keys pinned into the binary (comma-separated
# lowercase hex from `clack_release keygen`). Empty = updates fail closed.
set(CLACK_RELEASE_PUBKEYS "" CACHE STRING "Pinned Ed25519 release public keys (hex, comma-separated)")
set_source_files_properties(src/net/updater.c PROPERTIES COMPILE_DEFINITIONS
    "CLACK_RELEASE_PUBKEYS=\"${CLACK_RELEASE_PUBKEYS}\"")
if(OpenSSL_FOUND)
    target_link_libraries(clack_net PRIVATE OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(clack_net PRIVATE CLACK_HAVE_OPENSSL=1)
endif()
clack_strict(clack_net)

# Avatar renditions for the hub: PNG in, PNG out, no FFmpeg.
if(NOT CLACK_CLIENT_ONLY)
    add_library(clack_avatar STATIC src/media/avatar_normalize.c)
    target_link_libraries(clack_avatar PUBLIC clack_core PRIVATE PkgConfig::PNG)
    clack_strict(clack_avatar)
endif()

# Media (Part 3): sniffing, the content-addressed cache, FFmpeg decoding, the
# worker pool and the audio/video player. Depends on core, crypto (SHA-256
# content addressing), FFmpeg and SDL (audio output only); never on ui/.
# The codec half is SDL-free, so it can be tested headlessly. Client only: the
# hub never decodes media.
if(NOT CLACK_SERVER_ONLY)
add_library(clack_media_codec STATIC
    src/media/sniff.c
    src/media/ff_source.c
    src/media/decode.c
    src/media/emote_decode.c
    src/media/emote_encode.c
    src/media/avatar.c
    src/media/call_dsp.c
    src/media/call_video.c
    src/media/screen_annotate.c
    src/media/video_blur.c
    src/media/call_recorder.c
    src/media/captions.c
    src/media/screen_frame.c
    src/media/caption_engine.c
)
# Part 22: which FFmpeg a program gets is chosen per executable. By default
# it links the FFmpeg libraries directly (tools, tests); a target with
# the CLACK_FFMPEG_LAZY property instead links clack_ffmpeg_lazy, which loads
# them with dlopen/LoadLibrary on first media use (the desktop client: about
# 17 ms and 6 MB of RSS less at cold start).
add_library(clack_ffmpeg_lazy STATIC src/media/ff_lazy.c)
target_include_directories(clack_ffmpeg_lazy SYSTEM PRIVATE
    $<TARGET_PROPERTY:PkgConfig::FFMPEG,INTERFACE_INCLUDE_DIRECTORIES>)
list(GET FFMPEG_LIBRARY_DIRS 0 CLACK_FFMPEG_LIBDIR)
target_compile_definitions(clack_ffmpeg_lazy PRIVATE CLACK_FFMPEG_LIBDIR="${CLACK_FFMPEG_LIBDIR}")
target_link_libraries(clack_ffmpeg_lazy PUBLIC clack_core clack_platform Threads::Threads)
clack_strict(clack_ffmpeg_lazy)
add_library(clack_ffmpeg INTERFACE)
target_link_libraries(clack_ffmpeg INTERFACE
    "$<IF:$<BOOL:$<TARGET_PROPERTY:CLACK_FFMPEG_LAZY>>,clack_ffmpeg_lazy,PkgConfig::FFMPEG>")

target_include_directories(clack_media_codec SYSTEM PRIVATE
    $<TARGET_PROPERTY:PkgConfig::FFMPEG,INTERFACE_INCLUDE_DIRECTORIES>)
target_link_libraries(clack_media_codec PUBLIC clack_core clack_platform PRIVATE clack_ffmpeg)
if(NOT APPLE)
    target_link_libraries(clack_media_codec PRIVATE m)  # sqrtf (avatar circle mask, call DSP).
endif()
clack_strict(clack_media_codec)

if(APPLE)
    set(CLACK_SCREEN_CAPTURE_SRC src/media/screen_capture_macos.m)
elseif(WIN32)
    set(CLACK_SCREEN_CAPTURE_SRC src/media/screen_capture_win32.c)
else()
    set(CLACK_SCREEN_CAPTURE_SRC src/media/screen_capture_linux.c)
    if(GIO_FOUND AND PIPEWIRE_FOUND)
        list(APPEND CLACK_SCREEN_CAPTURE_SRC src/media/screen_portal.c src/media/screen_stream.c)
    endif()
endif()
add_library(clack_media STATIC
    src/media/cache.c
    src/media/worker.c
    src/media/player.c
    src/media/call_engine.c
    src/media/huddle_media.c
    ${CLACK_SCREEN_CAPTURE_SRC}
)
target_link_libraries(clack_media PUBLIC clack_core clack_crypto clack_net clack_media_codec $<LINK_ONLY:SDL3::SDL3>
    PRIVATE clack_ffmpeg PkgConfig::OPUS)
target_include_directories(clack_media SYSTEM PRIVATE
    $<TARGET_PROPERTY:PkgConfig::FFMPEG,INTERFACE_INCLUDE_DIRECTORIES>)
if(APPLE)
    target_link_libraries(clack_media PRIVATE "-framework ScreenCaptureKit" "-framework Foundation"
        "-framework ApplicationServices" "-framework CoreFoundation")
elseif(WIN32)
    target_link_libraries(clack_media PRIVATE gdi32 user32)
elseif(GIO_FOUND AND PIPEWIRE_FOUND)
    target_link_libraries(clack_media PRIVATE PkgConfig::GIO)
    target_include_directories(clack_media SYSTEM PRIVATE ${PIPEWIRE_INCLUDE_DIRS})
    target_compile_definitions(clack_media PRIVATE CLACK_HAVE_SCREENCAST=1)
endif()
# SDL3's usage requirements add the shared Homebrew prefix as a plain -I
# path, which would make FFmpeg's headers (found there too) trip -Wconversion.
# Link SDL3 only, and take its headers as SYSTEM includes.
target_include_directories(clack_media SYSTEM PRIVATE
    $<TARGET_PROPERTY:SDL3::SDL3,INTERFACE_INCLUDE_DIRECTORIES>)
clack_strict(clack_media)
endif()

add_library(clack_db STATIC src/db/db.c src/db/db_secure.c src/db/db_guard.c src/db/db_search.c src/db/search_query.c src/db/db_pins.c src/db/db_productivity.c src/db/db_notify.c src/db/crypt_vfs.c src/db/store.c)
target_link_libraries(clack_db PUBLIC clack_core clack_platform PRIVATE SQLite3::SQLite3)
clack_strict(clack_db)

if(NOT CLACK_SERVER_ONLY)
# Pure (SDL-free) UI logic, split out so it can be unit tested headlessly.
add_library(clack_ui_logic STATIC
    src/ui/model/text/input_edit.c
    src/ui/model/layout/text_cache.c
    src/ui/model/tables/directory.c
    src/ui/model/tables/message_window.c
    src/ui/model/layout/virtual_list.c
    src/ui/model/tables/media_table.c
    src/ui/model/text/rich_text.c
    src/ui/model/text/syntax_hl.c
    src/ui/model/layout/atlas_cache.c
    src/ui/model/text/emoji_search.c
    src/ui/model/tables/emote_table.c
    src/ui/model/tables/avatar_table.c
    src/ui/model/text/selection.c
    src/ui/model/settings/account_file.c
    src/ui/model/settings/workspace.c
    src/ui/theme/theme.c
    src/ui/theme/theme_json.c
    src/ui/model/settings/prefs.c
    src/ui/model/navigation/permalink.c
    src/ui/model/personal/unread.c
    src/ui/model/personal/typing.c
    src/ui/model/personal/pins.c
    src/ui/model/personal/receipts.c
    src/ui/model/personal/reminders.c
    src/ui/model/personal/bookmarks.c
    src/ui/model/text/snippet.c
    src/ui/model/text/mentions.c
    src/ui/model/text/slash_command.c
    src/ui/model/personal/notify_rules.c
    src/ui/model/sync/crdt.c
    src/ui/model/sync/canvas_crdt.c
    src/ui/model/sync/list_table.c
    src/ui/model/navigation/bookmarks_bar.c
    src/ui/model/navigation/sidebar_sections.c
    src/ui/model/navigation/quick_switcher.c
    src/ui/model/navigation/popout.c
)
# SDL is used only for SDL_murmur3_32 and file I/O (no window/video code in this library).
target_link_libraries(clack_ui_logic PUBLIC clack_core clack_net clay SDL3::SDL3)
clack_strict(clack_ui_logic)

# Clay is third-party: compiled in its own TU with warnings silenced, and its
# header is exposed as a SYSTEM include so it cannot trip -Werror in our code.
add_library(clay STATIC src/ui/render/clay_impl.c)
target_include_directories(clay SYSTEM PUBLIC third_party)
target_include_directories(clay PRIVATE src)  # ui/render/clay_util.h (Part 22 element listing).
target_compile_options(clay PRIVATE -w)
endif()

# ---------------------------------------------------------------------------
# Hub server (Part 2). Uses core, crypto, net and SQLite; never the UI.
# ---------------------------------------------------------------------------
if(NOT CLACK_CLIENT_ONLY)
    if(CLACK_SAML)
        set(CLACK_SAML_SRC
            server/enterprise/saml/saml_response.c
            server/enterprise/saml/saml_claims.c
            server/enterprise/saml/saml_signature.c
            server/enterprise/saml/saml_xml.c)
    else()
        set(CLACK_SAML_SRC server/enterprise/saml/saml_response_none.c)
    endif()
    add_library(clack_hub STATIC
        server/hub/rate_limit.c
        server/storage/segment_log.c
        server/storage/segment_format.c
        server/storage/segment_recover.c
        server/storage/segment_read.c
        server/storage/segment_compact.c
        server/storage/server_db.c
        server/storage/db_migrate.c
        server/storage/db_blobs.c
        server/features/account/db_users.c
        server/features/auth/db_sessions.c
        server/features/auth/db_invites.c
        server/features/channels/db_channels.c
        server/features/messaging/db_messages.c
        server/features/media/db_emoji.c
        server/features/productivity/db_productivity.c
        server/features/docs/db_docs.c
        server/enterprise/db_admin.c
        server/enterprise/db_audit.c
        server/enterprise/db_reports.c
        server/hub/hub_state.c
        server/hub/hub_load.c
        server/hub/hub_loop.c
        server/hub/hub_lifecycle.c
        server/hub/hub_send.c
        server/hub/hub_bootstrap.c
        server/features/channels/hub_channel_create.c
        server/features/messaging/hub_messages.c
        server/features/messaging/hub_sync.c
        server/hub/hub_routes.c
        server/features/media/hub_blob.c
        server/features/media/hub_emoji.c
        server/features/auth/hub_auth.c
        server/features/account/hub_profile.c
        server/features/calls/hub_call.c
        server/features/calls/hub_huddle.c
        server/features/calls/hub_udp_relay.c
        server/features/channels/hub_group.c
        server/hub/hub_worker.c
        server/storage/blob_store.c
        server/enterprise/rbac.c
        server/enterprise/audit_log.c
        server/storage/retention.c
        server/enterprise/hub_rbac.c
        server/enterprise/hub_admin_ops.c
        server/enterprise/hub_moderation.c
        server/enterprise/hub_sso.c
        server/enterprise/hub_saml.c
        server/enterprise/saml/saml_request.c
        ${CLACK_SAML_SRC}
        server/enterprise/hub_export.c
        server/enterprise/hub_scim.c
        server/export/export.c
        server/export/export_zip.c
        server/features/account/hub_account.c
        server/features/auth/hub_security.c
        server/ops/hub_metrics.c
        server/ops/hub_status.c
        server/ops/hub_http.c
        server/ops/hub_admin.c
        server/features/apps/hub_bots.c
        server/features/apps/hub_commands.c
        server/features/apps/hub_webhooks.c
        server/features/apps/slack_payload.c
        server/features/apps/db_apps.c
        server/ops/hub_ops.c
        server/features/auth/hub_invite.c
        server/features/productivity/hub_productivity.c
        server/features/channels/hub_channels.c
        server/enterprise/hub_fed_link.c
        server/enterprise/hub_fed_outbound.c
        server/enterprise/hub_fed_inbound.c
        server/features/docs/hub_docs.c
        server/features/auth/hub_guest.c
        server/storage/backup.c
        server/hub/config/config_settings.c
        server/hub/config/config_toml.c
        server/hub/config/config_load.c
    )
    target_include_directories(clack_hub PUBLIC server)
    target_link_libraries(clack_hub PUBLIC clack_core clack_crypto clack_net clack_avatar clack_platform
        PRIVATE SQLite3::SQLite3)
    if(CLACK_SAML)
        target_link_libraries(clack_hub PRIVATE PkgConfig::LIBXML2 OpenSSL::Crypto)
    endif()
    clack_strict(clack_hub)

    add_executable(clack_server server/main.c)
    target_link_libraries(clack_server PRIVATE clack_hub)
    clack_strict(clack_server)
    install(TARGETS clack_server RUNTIME DESTINATION bin)
    # Part 21: offline Slack-compatible export and its checker.
    add_executable(clack_export server/export/export_main.c)
    target_link_libraries(clack_export PRIVATE clack_hub)
    clack_strict(clack_export)
    if(CLACK_STATIC)
        target_link_options(clack_server PRIVATE -static)
        target_link_options(clack_export PRIVATE -static)
    endif()
    install(TARGETS clack_export RUNTIME DESTINATION bin)
endif()

# Part 22: release manifest keygen / sign / verify (runs on the release machine).
add_executable(clack_release tools/clack_release.c)
target_link_libraries(clack_release PRIVATE clack_crypto clack_platform)
clack_strict(clack_release)

# Part 22: libclack_client, the companion C ABI (include/clack/clack_client.h).
# Only the clack_* functions are exported; everything else stays hidden.
add_library(clack_client SHARED src/client/clack_client.c)
target_include_directories(clack_client PUBLIC include)
target_link_libraries(clack_client PRIVATE clack_net clack_crypto clack_core)
set_target_properties(clack_client PROPERTIES C_VISIBILITY_PRESET hidden VERSION 1.0.0 SOVERSION 1)
# The static libraries inside are built with default visibility, so the
# linker list is what keeps the ABI to the clack_* functions.
if(APPLE)
    target_link_options(clack_client PRIVATE
        "LINKER:-exported_symbols_list,${CMAKE_CURRENT_SOURCE_DIR}/src/client/clack_client.exports")
elseif(UNIX)
    target_link_options(clack_client PRIVATE
        "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/client/clack_client.map")
endif()
clack_strict(clack_client)
install(TARGETS clack_client LIBRARY DESTINATION lib RUNTIME DESTINATION bin ARCHIVE DESTINATION lib)
install(FILES include/clack/clack_client.h DESTINATION include/clack)

# Starter bot in C (tools/bots/README.md).
add_executable(clack_template_bot tools/bots/template_bot.c)
target_link_libraries(clack_template_bot PRIVATE clack_client)
clack_strict(clack_template_bot)

# Mock clients for load testing a running hub (see README).
add_executable(clack_loadgen tools/loadgen.c)
target_link_libraries(clack_loadgen PRIVATE clack_net clack_crypto)
clack_strict(clack_loadgen)

if(CLACK_SERVER_ONLY)
    # Server-only builds still run the server's own tests.
    enable_testing()
    foreach(t test_server_config test_invite_codes test_hub_metrics test_hub_routes test_seglog_crash
            test_avatar_normalize test_platform_udp)
        add_executable(${t} tests/unit/${t}.c)
        target_include_directories(${t} PRIVATE tests)
        target_link_libraries(${t} PRIVATE clack_hub clack_net clack_crypto)
        clack_strict(${t})
        add_test(NAME ${t} COMMAND ${t})
    endforeach()
    target_link_libraries(test_avatar_normalize PRIVATE PkgConfig::PNG)
    target_compile_definitions(test_server_config PRIVATE CLACK_DEPLOY_DIR="${CMAKE_SOURCE_DIR}/deploy")
    clack_poller_tests()
    clack_windows_server_tests()
    clack_server_fuzz_tests()
    clack_saml_tests()
    return()
endif()

# ---------------------------------------------------------------------------
# Application
# ---------------------------------------------------------------------------
add_executable(clack
    src/main.c
    src/cli.c
    src/self_check.c
    src/workspaces.c
    src/ui/app/app.c
    src/ui/render/render.c
    src/ui/render/text.c
    src/ui/render/view.c
    src/ui/app/input/app_input.c
    src/ui/app/input/app_keyboard.c
    src/ui/app/input/app_shortcuts.c
    src/ui/app/input/app_text_input.c
    src/ui/app/messaging/app_composer.c
    src/ui/app/input/app_modal.c
    src/ui/app/input/app_modal_submit.c
    src/ui/app/input/app_click.c
    src/ui/app/input/app_click_nav.c
    src/ui/app/input/app_click_chat.c
    src/ui/app/input/app_click_tools.c
    src/ui/app/messaging/app_media.c
    src/ui/app/messaging/app_emoji.c
    src/ui/app/account/app_auth.c
    src/ui/app/account/app_sso.c
    src/ui/app/account/app_profile.c
    src/ui/app/account/app_avatar_crop.c
    src/ui/app/calls/app_call.c
    src/ui/app/calls/app_call_draw.c
    src/ui/app/calls/app_huddle.c
    src/ui/app/calls/app_huddle_media.c
    src/ui/app/calls/app_captions.c
    src/ui/app/account/app_e2ee.c
    src/ui/app/channels/app_group.c
    src/ui/app/channels/app_search.c
    src/ui/app/app_part18.c
    src/ui/app/app_views.c
    src/ui/app/app_storage.c
    src/ui/app/app_prefs.c
    src/ui/app/messaging/app_messaging.c
    src/ui/app/personal/app_productivity.c
    src/ui/app/personal/app_productivity_b.c
    src/ui/app/personal/app_personal_sync.c
    src/ui/app/personal/app_later.c
    src/ui/app/personal/app_reminders.c
    src/ui/app/personal/app_scheduled.c
    src/ui/app/messaging/app_forward.c
    src/ui/app/messaging/app_snippets.c
    src/ui/app/messaging/app_translate.c
    src/ui/app/app_workspace.c
    src/ui/app/account/app_account.c
    src/ui/app/channels/app_channels.c
    src/ui/app/admin/app_admin.c
    src/ui/app/admin/app_admin_actions.c
    src/ui/app/admin/app_admin_apps.c
    src/ui/app/apps/app_apps.c
    src/ui/app/app_polish.c
    src/ui/platform/a11y.c
    src/ui/platform/a11y_focus.c
    src/ui/app/channels/app_docs.c
    src/ui/app/channels/app_doc_outbox.c
    src/ui/app/account/app_security.c
    src/ui/app/personal/app_notify.c
    src/ui/app/account/app_account_actions.c
    src/ui/platform/os_notify.c
    src/ui/render/glyph_atlas.c
    src/ui/render/rich_view.c
    src/ui/components/navigation/activity_bar.c
    src/ui/components/widgets/avatar.c
    src/ui/components/panels/call_bar.c
    src/ui/components/chat/chat_feed.c
    src/ui/components/chat/chat_feed_hit.c
    src/ui/components/chat/chat_feed_row.c
    src/ui/components/chat/chat_feed_media.c
    src/ui/components/chat/chat_feed_cards.c
    src/ui/components/chat/chat_feed_actions.c
    src/ui/components/chat/emoji_picker.c
    src/ui/components/widgets/icon.c
    src/ui/components/widgets/media_controls.c
    src/ui/components/dialogs/media_viewer.c
    src/ui/components/navigation/channel_header.c
    src/ui/components/dialogs/channel_views.c
    src/ui/components/dialogs/admin_console.c
    src/ui/components/dialogs/admin_apps.c
    src/ui/components/chat/input_bar.c
    src/ui/components/chat/key_change_notice.c
    src/ui/components/panels/member_list.c
    src/ui/components/dialogs/modals.c
    src/ui/components/settings/settings_modal.c
    src/ui/components/settings/settings_widgets.c
    src/ui/components/settings/settings_appearance.c
    src/ui/components/settings/settings_display.c
    src/ui/components/settings/settings_profile.c
    src/ui/components/settings/settings_devices.c
    src/ui/components/settings/settings_account.c
    src/ui/components/settings/settings_about.c
    src/ui/components/panels/side_panel.c
    src/ui/components/navigation/moderation_banner.c
    src/ui/components/navigation/server_key_banner.c
    src/ui/components/navigation/cache_replaced_banner.c
    src/ui/components/navigation/sidebar.c
    src/ui/components/chat/thread_panel.c
    src/ui/components/panels/pins_panel.c
    src/ui/components/panels/profile_panel.c
    src/ui/components/panels/productivity_views.c
    src/ui/components/panels/unreads_view.c
    src/ui/components/dialogs/welcome.c
    src/ui/components/settings/account_views.c
)
target_link_libraries(clack PRIVATE
    clack_core clack_crypto clack_keychain clack_net clack_db clack_media clack_ui_logic clay
    clack_platform clack_platform_desktop
    SDL3::SDL3 SDL3_ttf::SDL3_ttf
)
if(WIN32)
    # Part 17 / Part 20: taskbar badge (ITaskbarList3), clack:// registration.
    target_link_libraries(clack PRIVATE shell32 advapi32 ole32 gdi32 user32)
    # The .exe icon: the installers' shortcuts and the clack:// key point at it.
    enable_language(RC)
    target_sources(clack PRIVATE deploy/icons/clack.rc)
    # A GUI program: no console window on double-click.
    set_target_properties(clack PROPERTIES WIN32_EXECUTABLE ON)
endif()
clack_strict(clack)
# Part 22: FFmpeg is loaded on first media use, not at process start.
set_target_properties(clack PROPERTIES CLACK_FFMPEG_LAZY ON)
# Part 22: development builds find locales/ in the source tree; installs
# find them as <prefix>/share/clack/locales next to <prefix>/bin/clack.
target_compile_definitions(clack PRIVATE CLACK_SOURCE_LOCALES_DIR="${CMAKE_SOURCE_DIR}/locales")
install(TARGETS clack RUNTIME DESTINATION bin)
install(DIRECTORY locales/ DESTINATION share/clack/locales FILES_MATCHING PATTERN "*.json")
if(APPLE)
    # Part 15: Dock badge (Objective-C runtime).
    target_link_libraries(clack PRIVATE objc)
    # Re-sign with a stable identity when one is set up, so the keychain
    # does not prompt again after every rebuild (tools/dev-codesign-setup.sh).
    add_custom_command(TARGET clack POST_BUILD
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/dev-codesign.sh $<TARGET_FILE:clack>
        VERBATIM)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()

function(clack_test name source)
    add_executable(${name} ${source})
    target_include_directories(${name} PRIVATE tests)
    target_link_libraries(${name} PRIVATE ${ARGN})
    clack_strict(${name})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

clack_test(test_arena      tests/unit/test_arena.c      clack_core)
clack_test(test_ringbuf    tests/unit/test_ringbuf.c    clack_net)
clack_test(test_bench_part7 tests/unit/test_bench_part7.c clack_ui_logic clack_net)
clack_test(test_bigbuf     tests/unit/test_bigbuf.c     clack_core)
clack_test(test_str        tests/unit/test_str.c        clack_core)
clack_test(test_queue      tests/unit/test_queue.c      clack_core)
clack_test(test_unicode    tests/unit/test_unicode.c    clack_core)
clack_test(test_attachment tests/unit/test_attachment.c clack_core)
clack_test(test_protocol   tests/unit/test_protocol.c   clack_net PkgConfig::SODIUM)
clack_test(test_crypto     tests/unit/test_crypto.c     clack_crypto)
clack_test(test_e2ee       tests/unit/test_e2ee.c       clack_crypto clack_net clack_db clack_ui_logic PkgConfig::SODIUM)
clack_test(test_sender_keys tests/unit/test_sender_keys.c clack_crypto)
# The app layer is not a library: reuse the client's own objects, minus the entry point.
set(CLACK_APP_TESTS test_dm_replay test_auth_refused test_key_change test_moderation_warning test_cache_rollback test_attachment_errors test_reminder_restore test_unreads_view test_plain_client test_clicks test_canvas_sync)
if(NOT WIN32 AND NOT CLACK_CLIENT_ONLY)
    list(APPEND CLACK_APP_TESTS test_huddle_calls test_sso_sign_in)
endif()
foreach(app_test ${CLACK_APP_TESTS})
    clack_test(${app_test} tests/integration/${app_test}.c
        clack_core clack_crypto clack_keychain clack_net clack_db clack_media clack_ui_logic clay
        clack_platform clack_platform_desktop SDL3::SDL3 SDL3_ttf::SDL3_ttf)
    target_sources(${app_test} PRIVATE
        "$<FILTER:$<TARGET_OBJECTS:clack>,EXCLUDE,src/(main|cli|self_check)\\.c\\.|\\.rc\\.>")
    if(APPLE)
        target_link_libraries(${app_test} PRIVATE objc)
    elseif(WIN32)
        target_link_libraries(${app_test} PRIVATE shell32 advapi32 ole32 gdi32 user32)
    endif()
endforeach()
if(TARGET test_sso_sign_in)
    target_link_libraries(test_sso_sign_in PRIVATE clack_hub PkgConfig::SODIUM)
    if(CLACK_SAML)
        target_link_libraries(test_sso_sign_in PRIVATE OpenSSL::Crypto)
        target_compile_definitions(test_sso_sign_in PRIVATE CLACK_HAVE_SAML=1)
    endif()
    set_tests_properties(test_sso_sign_in PROPERTIES TIMEOUT 90)
endif()
if(TARGET test_huddle_calls)
    target_link_libraries(test_huddle_calls PRIVATE clack_hub)
    set_tests_properties(test_huddle_calls PROPERTIES TIMEOUT 60)
endif()
target_compile_definitions(test_clicks PRIVATE CLACK_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
clack_test(test_auth       tests/unit/test_auth.c       clack_crypto)
clack_test(test_bot_auth   tests/unit/test_bot_auth.c   clack_crypto)
clack_test(test_card       tests/unit/test_card.c       clack_core)
clack_test(test_keychain   tests/unit/test_keychain.c   clack_keychain clack_crypto)
clack_test(test_avatar_crop tests/unit/test_avatar_crop.c clack_core)
clack_test(test_avatar_table tests/unit/test_avatar_table.c clack_ui_logic)
clack_test(test_db         tests/unit/test_db.c         clack_db)
clack_test(test_search_query tests/unit/test_search_query.c clack_db)
clack_test(test_db_crypt   tests/unit/test_db_crypt.c   clack_db clack_crypto)
clack_test(test_bench_search tests/unit/test_bench_search.c clack_db clack_crypto)
clack_test(test_input_edit tests/unit/test_input_edit.c clack_ui_logic)
clack_test(test_text_cache tests/unit/test_text_cache.c clack_ui_logic)
clack_test(test_directory  tests/unit/test_directory.c  clack_ui_logic)
clack_test(test_message_window tests/unit/test_message_window.c clack_ui_logic)
clack_test(test_virtual_list   tests/unit/test_virtual_list.c   clack_ui_logic)
clack_test(test_rich_text      tests/unit/test_rich_text.c      clack_ui_logic)
clack_test(test_syntax_hl      tests/unit/test_syntax_hl.c      clack_ui_logic)
clack_test(test_unfurl         tests/unit/test_unfurl.c         clack_net)
clack_test(test_sso_flow       tests/unit/test_sso_flow.c       clack_net clack_crypto)
clack_test(test_atlas_cache    tests/unit/test_atlas_cache.c    clack_ui_logic)
clack_test(test_permalink      tests/unit/test_permalink.c      clack_ui_logic)
clack_test(test_unread_divider tests/unit/test_unread_divider.c clack_ui_logic)
clack_test(test_reminders      tests/unit/test_reminders.c      clack_ui_logic clack_net clack_crypto)
clack_test(test_emoji_search   tests/unit/test_emoji_search.c   clack_ui_logic)
clack_test(test_emote_table    tests/unit/test_emote_table.c    clack_ui_logic)
clack_test(test_selection      tests/unit/test_selection.c      clack_ui_logic)
clack_test(test_account_file   tests/unit/test_account_file.c   clack_ui_logic)
clack_test(test_theme          tests/unit/test_theme.c          clack_ui_logic)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_theme PRIVATE m)  # pow() for the WCAG luminance check.
endif()
# Part 15: mentions, notifications, 2FA, multi-device key sync.
clack_test(test_mentions       tests/unit/test_mentions.c       clack_ui_logic)
clack_test(test_slash_command  tests/unit/test_slash_command.c  clack_ui_logic)
clack_test(test_canvas_crdt    tests/unit/test_canvas_crdt.c    clack_ui_logic)
clack_test(test_lists_table    tests/unit/test_lists_table.c    clack_ui_logic)
clack_test(test_sidebar_sections tests/unit/test_sidebar_sections.c clack_ui_logic)
clack_test(test_doc_keys       tests/unit/test_doc_keys.c       clack_crypto clack_core)
clack_test(test_federation_sig tests/unit/test_federation_sig.c clack_net clack_crypto clack_core)
clack_test(test_dnd_schedule   tests/unit/test_dnd_schedule.c   clack_ui_logic)
# Part 17: cross-platform layer.
clack_test(test_platform_paths tests/unit/test_platform_paths.c clack_platform clack_platform_desktop clack_crypto)
target_compile_definitions(test_platform_paths PRIVATE CLACK_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
clack_test(test_platform_net   tests/unit/test_platform_net.c   clack_platform)
clack_test(test_platform_udp   tests/unit/test_platform_udp.c   clack_platform)
clack_poller_tests()
clack_windows_server_tests()
clack_test(test_os_notify      tests/unit/test_os_notify.c      clack_ui_logic clack_platform clack_platform_desktop)
if(WIN32)
    clack_test(test_toast_win  tests/integration/test_toast_win.c clack_core clack_platform_desktop)
    target_link_libraries(test_toast_win PRIVATE user32 advapi32 ole32 runtimeobject)
endif()
clack_test(test_totp           tests/unit/test_totp.c           clack_crypto clack_core)
clack_test(test_device_sync    tests/unit/test_device_sync.c    clack_crypto PkgConfig::SODIUM)
# Hub tests need clack_hub, which client-only builds leave out.
if(NOT CLACK_CLIENT_ONLY)
    clack_test(test_rate_limit tests/unit/test_rate_limit.c clack_hub)
    clack_test(test_hub_routes tests/unit/test_hub_routes.c clack_hub clack_net clack_crypto)
    clack_test(test_invite_codes tests/unit/test_invite_codes.c clack_hub clack_net clack_crypto)
    clack_test(test_resumable_blob tests/unit/test_resumable_blob.c clack_hub clack_crypto)
endif()
clack_test(test_cache_lru tests/unit/test_cache_lru.c clack_media clack_crypto)
if(NOT CLACK_CLIENT_ONLY)
    clack_test(test_segment_log   tests/unit/test_segment_log.c   clack_hub)
    clack_test(test_seglog_crash  tests/unit/test_seglog_crash.c  clack_hub)
    clack_test(test_avatar_normalize tests/unit/test_avatar_normalize.c clack_avatar PkgConfig::PNG)
    clack_test(test_hub_metrics   tests/unit/test_hub_metrics.c   clack_hub)
    clack_test(test_server_config tests/unit/test_server_config.c clack_hub)
    target_compile_definitions(test_server_config PRIVATE CLACK_DEPLOY_DIR="${CMAKE_SOURCE_DIR}/deploy")
    # Part 21: roles, audit chain, retention GC.
    clack_test(test_rbac          tests/unit/test_rbac.c          clack_hub)
    clack_test(test_audit_log     tests/unit/test_audit_log.c     clack_hub SQLite3::SQLite3)
    clack_test(test_retention_gc  tests/unit/test_retention_gc.c  clack_hub)
endif()
clack_test(test_oidc_jwt tests/unit/test_oidc_jwt.c clack_crypto PkgConfig::SODIUM)
if(TARGET OpenSSL::Crypto)
    target_link_libraries(test_oidc_jwt PRIVATE OpenSSL::Crypto)
    target_compile_definitions(test_oidc_jwt PRIVATE CLACK_HAVE_OPENSSL=1)
endif()
# Loopback hub integration tests (POSIX process helpers for test_part8/12;
# portable hub tests enabled on all OSes).
if(NOT WIN32 AND NOT CLACK_CLIENT_ONLY)
    clack_test(test_hub        tests/integration/test_hub.c clack_hub clack_net clack_crypto clack_media_codec)
    set_tests_properties(test_hub PROPERTIES TIMEOUT 120)
    clack_test(test_part8      tests/integration/test_part8.c clack_hub clack_net clack_crypto)
    target_compile_definitions(test_part8 PRIVATE CLACK_SERVER_BIN="$<TARGET_FILE:clack_server>")
    set_tests_properties(test_part8 PROPERTIES TIMEOUT 120)
    clack_test(test_part9      tests/integration/test_part9.c clack_hub clack_net clack_crypto)
    set_tests_properties(test_part9 PROPERTIES TIMEOUT 120)
    clack_test(test_part10     tests/integration/test_part10.c clack_hub clack_net clack_crypto)
    set_tests_properties(test_part10 PROPERTIES TIMEOUT 120)
    clack_test(test_part11     tests/integration/test_part11.c clack_hub clack_net clack_crypto clack_db)
    set_tests_properties(test_part11 PROPERTIES TIMEOUT 120)
    clack_test(test_part14     tests/integration/test_part14.c clack_hub clack_net clack_crypto clack_ui_logic)
    set_tests_properties(test_part14 PROPERTIES TIMEOUT 120)
    clack_test(test_part15     tests/integration/test_part15.c clack_hub clack_net clack_crypto clack_ui_logic)
    set_tests_properties(test_part15 PROPERTIES TIMEOUT 180)
    clack_test(test_part16     tests/integration/test_part16.c clack_hub clack_net clack_crypto clack_ui_logic)
    set_tests_properties(test_part16 PROPERTIES TIMEOUT 180)
    clack_test(test_part18     tests/integration/test_part18.c clack_hub clack_net clack_crypto clack_db clack_ui_logic)
    set_tests_properties(test_part18 PROPERTIES TIMEOUT 180)
    clack_test(test_part19     tests/integration/test_part19.c clack_hub clack_net clack_crypto clack_media_codec)
    set_tests_properties(test_part19 PROPERTIES TIMEOUT 180)
    clack_test(test_part21     tests/integration/test_part21.c clack_hub clack_net clack_crypto)
    set_tests_properties(test_part21 PROPERTIES TIMEOUT 180)
    # Part 22: the companion ABI against an in-process hub.
    clack_test(test_slack_payload tests/unit/test_slack_payload.c clack_hub)
    clack_test(test_apps       tests/integration/test_apps.c clack_client clack_hub clack_net clack_crypto)
    set_tests_properties(test_apps PROPERTIES TIMEOUT 120)
    clack_test(test_client_abi tests/integration/test_client_abi.c clack_client clack_hub clack_net clack_crypto)
    set_tests_properties(test_client_abi PROPERTIES TIMEOUT 120)
    clack_test(test_no_plaintext tests/integration/test_no_plaintext.c clack_hub clack_net clack_crypto)
    target_compile_definitions(test_no_plaintext PRIVATE CLACK_LOADGEN_BIN="$<TARGET_FILE:clack_loadgen>")
    add_dependencies(test_no_plaintext clack_loadgen)
    set_tests_properties(test_no_plaintext PROPERTIES TIMEOUT 120)
endif()
clack_test(test_part20 tests/integration/test_part20.c clack_net clack_crypto clack_db clack_media_codec clack_ui_logic)
set_tests_properties(test_part20 PROPERTIES TIMEOUT 120)

# Part 13: multi-workspace client & quick switcher.
clack_test(test_workspace_manager tests/unit/test_workspace_manager.c clack_ui_logic)
clack_test(test_quick_switcher tests/unit/test_quick_switcher.c clack_ui_logic)
if(TARGET OpenSSL::SSL AND NOT WIN32 AND NOT CLACK_CLIENT_ONLY)
    clack_test(test_part12 tests/integration/test_part12.c
               clack_hub clack_net clack_crypto clack_ui_logic OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(test_part12 PRIVATE CLACK_SERVER_BIN="$<TARGET_FILE:clack_server>")
    add_dependencies(test_part12 clack_server)
    set_tests_properties(test_part12 PROPERTIES TIMEOUT 180)
endif()
clack_test(test_media_decode tests/unit/test_media_decode.c clack_media clack_media_codec PkgConfig::SODIUM)
target_compile_definitions(test_media_decode PRIVATE CLACK_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
set_tests_properties(test_media_decode PROPERTIES TIMEOUT 300)
# Part 22: the client's on-demand FFmpeg loader, linked the way clack links it.
clack_test(test_ff_lazy tests/unit/test_ff_lazy.c clack_media_codec clack_platform)
set_target_properties(test_ff_lazy PROPERTIES CLACK_FFMPEG_LAZY ON)
target_compile_definitions(test_ff_lazy PRIVATE CLACK_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
clack_test(test_media_table tests/unit/test_media_table.c clack_ui_logic)
clack_test(test_media_player tests/unit/test_media_player.c clack_media SDL3::SDL3)
target_compile_definitions(test_media_player PRIVATE CLACK_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
set_tests_properties(test_media_player PROPERTIES TIMEOUT 120)
# Part 6 & Part 19: real-time voice/video calls & group huddles.
clack_test(test_media_crypto       tests/unit/test_media_crypto.c       clack_crypto)
clack_test(test_update_manifest    tests/unit/test_update_manifest.c    clack_crypto)
clack_test(test_updater            tests/unit/test_updater.c            clack_net)
clack_test(test_push_payload       tests/unit/test_push_payload.c       clack_net)
clack_test(test_i18n               tests/unit/test_i18n.c               clack_core)
target_compile_definitions(test_i18n PRIVATE CLACK_LOCALES_DIR="${CMAKE_SOURCE_DIR}/locales")
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    # Part 22: locales/en.json must list every TR() msgid in src/.
    add_test(NAME i18n_msgids COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/i18n/extract.py --check)
    add_test(NAME bots_python COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tools/bots/tests/test_bots.py)
endif()
clack_test(test_group_media_crypto tests/unit/test_group_media_crypto.c clack_net clack_crypto)
clack_test(test_screen_annotate    tests/unit/test_screen_annotate.c    clack_media_codec clack_platform)
clack_test(test_captions           tests/unit/test_captions.c           clack_media_codec clack_platform)
clack_test(test_jitter             tests/unit/test_jitter.c             clack_net PkgConfig::OPUS)
if(NOT APPLE)
    target_link_libraries(test_jitter PRIVATE m)  # sin() for the synthetic tone.
endif()
clack_test(test_call_dsp     tests/unit/test_call_dsp.c     clack_media_codec)
clack_test(test_screen_frame tests/unit/test_screen_frame.c clack_media_codec)
clack_test(test_call_engine  tests/unit/test_call_engine.c  clack_media SDL3::SDL3)
if(NOT APPLE AND NOT WIN32 AND GIO_FOUND AND PIPEWIRE_FOUND)
    # Needs a D-Bus session and a PipeWire daemon (tools/ci/screen_share.sh); skipped without them.
    clack_test(test_screen_share_linux tests/integration/test_screen_share_linux.c clack_media PkgConfig::GIO
        PkgConfig::PIPEWIRE SDL3::SDL3)
    set_tests_properties(test_screen_share_linux PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
endif()
if(UNIX AND NOT APPLE)
    # Needs Sway and wtype (tools/ci/idle_wayland.sh); skipped without a Wayland session.
    clack_test(test_idle_wayland tests/integration/test_idle_wayland.c clack_platform_desktop)
    set_tests_properties(test_idle_wayland PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
endif()
clack_test(test_huddle_media tests/unit/test_huddle_media.c clack_media PkgConfig::OPUS)

# ---------------------------------------------------------------------------
# Fuzzing (Part 3): media decoders and the wire protocol.
#   Replay drivers are always built and run by ctest over the fixtures.
#   -DCLACK_FUZZ=ON additionally builds libFuzzer binaries (needs an LLVM
#   clang with -fsanitize=fuzzer; Apple's clang does not ship it).
# ---------------------------------------------------------------------------
clack_fuzz(fuzz_media      tests/fuzz/fuzz_media.c      clack_media)
clack_fuzz(fuzz_protocol   tests/fuzz/fuzz_protocol.c   clack_net)
clack_fuzz(fuzz_theme_json tests/fuzz/fuzz_theme_json.c clack_ui_logic)
add_test(NAME fuzz_media_replay      COMMAND fuzz_media_replay      ${CMAKE_SOURCE_DIR}/tests/fixtures/media)
add_test(NAME fuzz_protocol_replay   COMMAND fuzz_protocol_replay   ${CMAKE_SOURCE_DIR}/tests/fixtures/protocol)
add_test(NAME fuzz_theme_json_replay COMMAND fuzz_theme_json_replay ${CMAKE_SOURCE_DIR}/tests/fixtures/theme)
set_tests_properties(fuzz_media_replay PROPERTIES TIMEOUT 300)
if(NOT CLACK_CLIENT_ONLY)
    clack_server_fuzz_tests()
    clack_saml_tests()
endif()
