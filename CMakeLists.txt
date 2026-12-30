cmake_minimum_required(VERSION 3.13)
project(RaspSDR)

include(ExternalProject)

set(UPSTREAM_DIR ${CMAKE_SOURCE_DIR})

find_program(MINIFY_COMMAND NAMES minify)

option(ZYNQ "Build for Zynq7000 serial based WebSDR" ON)
option(ENABLE_ACARS "Enable VHF ACARS decoder" ON)
option(ENABLE_HDFL "Enable HFDL" ON)
option(NATIVE_HARNESS "Build a native fake-hardware browser test harness" OFF)

if(NOT CMAKE_BUILD_TYPE)
   set(CMAKE_BUILD_TYPE Release)
   message(STATUS "Build type not specified: defaulting to Release")
endif(NOT CMAKE_BUILD_TYPE)

# little gain but slow rebuild
# set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
set(CMAKE_CXX_STANDARD 11)

if(WIN32)
    set(ENABLE_ACARS OFF)
    add_compile_definitions(_GNU_SOURCE __USE_MINGW_ANSI_STDIO=1 FD_SETSIZE=1024)
    add_compile_options(-include "${UPSTREAM_DIR}/win32/include/win32_posix.h")
else()
    add_compile_definitions(_GNU_SOURCE)
endif()

option(OPENSDR_AVX2 "Enable AVX2/FMA SIMD on x86_64 builds (OFF for portable releases; FFTW3 still uses runtime AVX2)" OFF)
set(OPENSDR_SIMD_FLAGS "")
if(OPENSDR_AVX2 AND (CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64|x86-64"))
    set(OPENSDR_SIMD_FLAGS " -mavx2 -mfma")
    message(STATUS "OpenSDR SIMD enabled:${OPENSDR_SIMD_FLAGS}")
endif()

set(CMAKE_CXX_FLAGS "-Wall -fsingle-precision-constant -ffast-math -pthread")
set(CMAKE_CXX_FLAGS_DEBUG "-g -O0")
set(CMAKE_CXX_FLAGS_RELEASE "-g -O3${OPENSDR_SIMD_FLAGS}")

set(CMAKE_C_FLAGS "-Wall -fsingle-precision-constant -ffast-math")
set(CMAKE_C_FLAGS_DEBUG "-g -O0")
set(CMAKE_C_FLAGS_RELEASE "-g -O3${OPENSDR_SIMD_FLAGS}")

if(WIN32)
    set(PLATFORM_INC "${UPSTREAM_DIR}/win32/include" "${UPSTREAM_DIR}/win32" "${UPSTREAM_DIR}/native" zynq)
    set(SDRPLAY_INC_DIR "C:/Program Files/SDRplay/API/inc")
    if(EXISTS "${SDRPLAY_INC_DIR}/sdrplay_api.h")
        message(STATUS "Found SDRplay API v3 headers: ${SDRPLAY_INC_DIR}")
        list(APPEND PLATFORM_INC "${SDRPLAY_INC_DIR}")
        add_compile_definitions(HAVE_SDRPLAY_API)
    endif()
else()
    set(PLATFORM_INC "${UPSTREAM_DIR}/native" zynq)
    set(_sp_candidates "/usr/local/include" "/usr/include")
    if(DEFINED SDRPLAY_INC_DIR AND NOT "${SDRPLAY_INC_DIR}" STREQUAL "")
        list(INSERT _sp_candidates 0 "${SDRPLAY_INC_DIR}")
    endif()
    foreach(_sp_inc ${_sp_candidates})
        if(EXISTS "${_sp_inc}/sdrplay_api.h")
            message(STATUS "Found SDRplay API v3 headers: ${_sp_inc}")
            list(APPEND PLATFORM_INC "${_sp_inc}")
            add_compile_definitions(HAVE_SDRPLAY_API)
            break()
        endif()
    endforeach()
endif()
if(NATIVE_HARNESS)
    set(PLATFORM_SRCS
        "${UPSTREAM_DIR}/native/eeprom.cpp"
        "${UPSTREAM_DIR}/native/peri.cpp"
        "${UPSTREAM_DIR}/native/sdrplay_bridge.cpp"
        "${UPSTREAM_DIR}/native/rtlsdr_bridge.cpp"
        "${UPSTREAM_DIR}/native/rx888_bridge.cpp"
        "${UPSTREAM_DIR}/native/system.cpp"
        "${UPSTREAM_DIR}/zynq/leds.cpp"
        "${UPSTREAM_DIR}/zynq/timer.cpp"
    )
    if(WIN32)
        list(APPEND PLATFORM_SRCS
            "${UPSTREAM_DIR}/win32/win_compat.cpp"
        )
    endif()
else()
    file(GLOB PLATFORM_SRCS
        "${UPSTREAM_DIR}/zynq/*.cpp"
    )
endif()

# Detect if host system is 32-bit ARM (Zynq7000) vs x86_64 / aarch64
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" AND NOT NATIVE_HARNESS)
    set(PLATFORM_FLAGS -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard  -mvectorize-with-neon-quad)
    set(PLATFORM_DEFINES 
            # for CMSIS
        ARM_MATH_NEON
        ARM_MATH_LOOPUNROLL

        # for SIMD
        __ARM_NEON
    )
else()
    set(PLATFORM_FLAGS -ffast-math)
    set(ENABLE_HDFL OFF)
    SET(EMULATOR ON)
endif()

find_package(PkgConfig REQUIRED)
INCLUDE(GNUInstallDirs)

pkg_check_modules(FFTW3 REQUIRED fftw3f)
pkg_check_modules(ZLIB REQUIRED zlib)
pkg_check_modules(FDKAAC REQUIRED fdk-aac)
if(NOT WIN32 AND NOT NATIVE_HARNESS)
    pkg_check_modules(GPS REQUIRED libgps)
    pkg_check_modules(UNWIND REQUIRED libunwind)
endif()
pkg_check_modules(SQLite3 REQUIRED sqlite3)
pkg_check_modules(CURL REQUIRED libcurl)
pkg_check_modules(SSL REQUIRED openssl)

if (EMULATOR)
    pkg_check_modules(CONFIG REQUIRED libconfig++)
else()
    set(CONFIG_LIBRARIES "/usr/lib/libconfig++.a")
endif()

if(EMULATOR AND NOT WIN32)
    find_library(CRYPT_LIBRARY crypt REQUIRED)
endif()

find_program(CCACHE_FOUND ccache)

if(CCACHE_FOUND)
    MESSAGE("CCache is Enabled")
    set_property(GLOBAL PROPERTY RULE_LAUNCH_COMPILE ccache)
endif(CCACHE_FOUND)

if(ENABLE_HDFL)
    ## HFDL external depedency

    add_subdirectory(${UPSTREAM_DIR}/externals/dumphfdl)
endif(ENABLE_HDFL)

if(ENABLE_ACARS)
    set(ACARSDEC_DIR ${UPSTREAM_DIR}/externals/acarsdec)
    add_executable(acarsdec
        ${UPSTREAM_DIR}/externals/acarsdec_raw.c
        ${ACARSDEC_DIR}/acars.c
        ${ACARSDEC_DIR}/fileout.c
        ${ACARSDEC_DIR}/label.c
        ${ACARSDEC_DIR}/lib.c
        ${ACARSDEC_DIR}/msk.c
        ${ACARSDEC_DIR}/netout.c
        ${ACARSDEC_DIR}/output.c
        ${ACARSDEC_DIR}/statsd.c
    )
    set_target_properties(acarsdec PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
    target_compile_definitions(acarsdec PRIVATE _DEFAULT_SOURCE _FILE_OFFSET_BITS=64)
    target_include_directories(acarsdec PRIVATE ${ACARSDEC_DIR})
    target_link_libraries(acarsdec PRIVATE m pthread)
    set_target_properties(acarsdec PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})
endif()

###########################################################

SET(EXT_SRCS ${PROJECT_BINARY_DIR}/extint.cpp ${UPSTREAM_DIR}/extensions/ext.cpp)

SET(EXTENSIONS
    ACARS
    AIS
    ALE_2G
    colormap
    CW_decoder
    CW_skimmer
    digi_modes
    FAX
    FFT
    FSK
    FT8
    IBP_scan
    iframe
    IQ_display
    NAVTEX
    noise_blank
    noise_filter
    S_meter
    space_weather
    SSTV
    timecode
    waterfall
    wspr
)

if(NOT ENABLE_ACARS)
    list(REMOVE_ITEM EXTENSIONS ACARS)
endif()

if(ENABLE_HDFL)
    list(APPEND EXTENSIONS HFDL)
endif(ENABLE_HDFL)

list(SORT EXTENSIONS)

SET(GEN_EXT_MAIN "// auto-generated file -- do not edit by hand\n")
STRING(APPEND GEN_EXT_MAIN "void extint_init() {\n")

if(${CMAKE_C_COMPILER} MATCHES "clang")
    set(EXT_DEFINITIONS USE_CONSOLEIO USE_KIWI HFDL)
else()
    set(EXT_DEFINITIONS USE_CONSOLEIO USE_KIWI __UINT64_FMTx__="lld" HFDL)
endif()

set(EXT_INCLUDES
    "${UPSTREAM_DIR}/extensions/FT8/ft8_lib"
    "${UPSTREAM_DIR}/extensions/DRM/dream/datadecoding"
    "${UPSTREAM_DIR}/extensions/DRM/dream/SDC"
)

FOREACH(ext_name ${EXTENSIONS})
    FILE(GLOB_RECURSE SRCS
        "${UPSTREAM_DIR}/extensions/${ext_name}/*.cpp"
    )
    FILE(GLOB_RECURSE C_SRCS
        "${UPSTREAM_DIR}/extensions/${ext_name}/*.c"
    )

    LIST(APPEND EXT_SRCS ${SRCS} ${C_SRCS})

    FOREACH(file_name ${SRCS})
        set_source_files_properties(${file_name} PROPERTIES COMPILE_DEFINITIONS "${EXT_DEFINITIONS}")
        set_source_files_properties(${file_name} PROPERTIES INCLUDE_DIRECTORIES "${EXT_INCLUDES}")
    ENDFOREACH()

    FOREACH(file_name ${C_SRCS})
        set_source_files_properties(${file_name} PROPERTIES COMPILE_DEFINITIONS "${EXT_DEFINITIONS}")
        set_source_files_properties(${file_name} PROPERTIES INCLUDE_DIRECTORIES "${EXT_INCLUDES}")
    ENDFOREACH()

    STRING(APPEND GEN_EXT_MAIN "\textern void ${ext_name}_main()\;\n${ext_name}_main()\;\n")
ENDFOREACH()

STRING(APPEND GEN_EXT_MAIN "}")
FILE(GENERATE
    OUTPUT ${PROJECT_BINARY_DIR}/extint.cpp
    CONTENT ${GEN_EXT_MAIN}
)

file(GLOB_RECURSE KIWI_SRCS
    ${PLATFORM_SRCS}
    "gps/*.cpp"
    "${UPSTREAM_DIR}/gps/sats.cpp"

    "${UPSTREAM_DIR}/main.cpp"
    "${UPSTREAM_DIR}/rx/*.cpp"
    "${UPSTREAM_DIR}/web/*.cpp"
    "${UPSTREAM_DIR}/net/*.cpp"
    "${UPSTREAM_DIR}/support/*.cpp"
    "${UPSTREAM_DIR}/ui/admin.cpp"
    "${UPSTREAM_DIR}/init/*.cpp"
    "${UPSTREAM_DIR}/si5351/*.cpp"

    "${UPSTREAM_DIR}/pkgs/sdrpp_server/*.cpp"
    "${UPSTREAM_DIR}/pkgs/mongoose/*.cpp"
    "${UPSTREAM_DIR}/pkgs/sha256/*.cpp"
    "${UPSTREAM_DIR}/pkgs/mqtt-c/*.c"
)

set(SUPER_NR_SOURCES
    "${UPSTREAM_DIR}/rx/super_nr/super_nr.c"
    "${UPSTREAM_DIR}/rx/super_nr/audio.cpp"
)
# Finite checks and the recovered single-precision equations require IEEE math.
set_source_files_properties(${SUPER_NR_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-fno-fast-math;-ffp-contract=off"
)

add_executable(websdr.bin ${KIWI_SRCS} ${EXT_SRCS}
    "${UPSTREAM_DIR}/rx/super_nr/super_nr.c"
    "${UPSTREAM_DIR}/extensions/DRM/dream/resample/AudioResample.cpp"
    "${UPSTREAM_DIR}/extensions/DRM/dream/resample/Resample.cpp"
    "${UPSTREAM_DIR}/extensions/DRM/dream/resample/ResampleFilter.cpp"
    ${CMAKE_BINARY_DIR}/edata_always.cpp ${CMAKE_BINARY_DIR}/edata_always2.cpp ${CMAKE_BINARY_DIR}/edata_embed.cpp
)
#add_dependencies(websdr.bin kiwi_gen_h)

target_include_directories(websdr.bin PUBLIC
    "."
    ${PLATFORM_INC}
    "gps"
    ${PROJECT_BINARY_DIR}
    "${UPSTREAM_DIR}/"
    "${UPSTREAM_DIR}/support"
    "${UPSTREAM_DIR}/init"
    "${UPSTREAM_DIR}/rx"
    "${UPSTREAM_DIR}/web"
    "${UPSTREAM_DIR}/dev"
    "${UPSTREAM_DIR}/rx/CuteSDR"
    "${UPSTREAM_DIR}/rx/csdr"
    "${UPSTREAM_DIR}/rx/Teensy"
    "${UPSTREAM_DIR}/rx/kiwi"
    "${UPSTREAM_DIR}/rx/wdsp"
    "${UPSTREAM_DIR}/rx/CMSIS"
    "${UPSTREAM_DIR}/rx/fldigi/rsid"
    "${UPSTREAM_DIR}/rx/fldigi"
    "${UPSTREAM_DIR}/net"

    "${UPSTREAM_DIR}/extensions"
    "${UPSTREAM_DIR}/extensions/noise_blank"
    "${UPSTREAM_DIR}/extensions/wspr"
    "${UPSTREAM_DIR}/extensions/DRM"
    "${UPSTREAM_DIR}/extensions/FT8"
    "${UPSTREAM_DIR}/extensions/noise_filter"
    "${UPSTREAM_DIR}/extensions/DRM/dream"
    "${UPSTREAM_DIR}/extensions/DRM/dream/resample"

    "${UPSTREAM_DIR}/pkgs/jsmn"
    "${UPSTREAM_DIR}/pkgs/mongoose"
    "${UPSTREAM_DIR}/pkgs/sha256"
    "${UPSTREAM_DIR}/pkgs/utf8/"
    "${UPSTREAM_DIR}/pkgs/mqtt-c/"
)

target_include_directories(websdr.bin PUBLIC ${FFTW3_INCLUDE_DIRS} ${CURL_INCLUDE_DIRS} ${SSL_INCLUDE_DIRS} ${FDKAAC_INCLUDE_DIRS} ${ZLIB_INCLUDE_DIRS} ${CONFIG_INCLUDE_DIRS})

target_link_directories(websdr.bin PUBLIC
    ${GLFW3_LIBRARY_DIRS}
    ${FFTW3_LIBRARY_DIRS}
    ${ZLIB_LIBRARY_DIRS}
    ${FDKAAC_LIBRARY_DIRS}
    ${CONFIG_LIBRARY_DIRS}
    ${CURL_LIBRARY_DIRS}
    ${SSL_LIBRARY_DIRS}
)

if(WIN32)
    set_target_properties(websdr.bin PROPERTIES OUTPUT_NAME "websdr")
    target_link_libraries(websdr.bin PRIVATE
        ${FFTW3_LIBRARIES}
        fftw3f_threads
        ${ZLIB_LIBRARIES}
        ${FDKAAC_LIBRARIES}
        ${CONFIG_LIBRARIES}
        ${CURL_LIBRARIES}
        ${SSL_LIBRARIES}
        ws2_32
        iphlpapi
        bcrypt
        winmm
        pthread
    )
elseif(NATIVE_HARNESS)
    target_link_options(websdr.bin PRIVATE -Wl,--as-needed)
    target_link_libraries(websdr.bin PRIVATE
        ${FFTW3_LIBRARIES}
        fftw3f_threads
        ${ZLIB_LIBRARIES}
        ${FDKAAC_LIBRARIES}
        ${CONFIG_LIBRARIES}
        ${CURL_LIBRARIES}
        ${SSL_LIBRARIES}
        ${CMAKE_DL_LIBS}
        pthread
    )
else()
    target_link_libraries(websdr.bin PRIVATE
        libfftw3f.a libfftw3f_threads.a
        ${ZLIB_LIBRARIES}
        ${GPS_LIBRARIES}
        ${FDKAAC_LIBRARIES}
        ${UNWIND_LIBRARIES}
        ${CONFIG_LIBRARIES}
        ${CURL_LIBRARIES}
        ${SSL_LIBRARIES}
    )
endif()

if(EMULATOR AND NOT WIN32)
    target_link_libraries(websdr.bin PRIVATE ${CRYPT_LIBRARY})
endif()

if(NATIVE_HARNESS)
    target_compile_definitions(websdr.bin PUBLIC NATIVE_HARNESS)
endif()

if(NATIVE_HARNESS AND NOT WIN32)
    enable_testing()
    add_executable(test_super_nr tests/test_super_nr.c
        "${UPSTREAM_DIR}/rx/super_nr/super_nr.c")
    target_include_directories(test_super_nr PRIVATE
        "${UPSTREAM_DIR}/rx/super_nr" ${FFTW3_INCLUDE_DIRS})
    target_compile_options(test_super_nr PRIVATE -fno-fast-math -ffp-contract=off)
    target_link_libraries(test_super_nr PRIVATE libfftw3f.a m)
    add_test(NAME super_nr COMMAND test_super_nr)

    add_executable(test_super_nr_audio tests/test_super_nr_audio.cpp ${SUPER_NR_SOURCES})
    target_include_directories(test_super_nr_audio PRIVATE
        "${UPSTREAM_DIR}/rx/super_nr" ${FFTW3_INCLUDE_DIRS})
    target_compile_options(test_super_nr_audio PRIVATE -fno-fast-math -ffp-contract=off)
    target_link_libraries(test_super_nr_audio PRIVATE libfftw3f.a m)
    add_test(NAME super_nr_audio COMMAND test_super_nr_audio)
    add_executable(test_airband_si5351
        tests/test_airband_si5351.cpp
        si5351/si5351.cpp
    )
    target_include_directories(test_airband_si5351 PRIVATE "${UPSTREAM_DIR}")
    add_test(NAME airband_si5351 COMMAND test_airband_si5351)

    add_executable(test_fst4w_reporter tests/test_fst4w_reporter.cpp
        extensions/FT8/FST4WReporter.cpp)
    target_include_directories(test_fst4w_reporter PRIVATE
        "${UPSTREAM_DIR}/extensions/FT8" ${CURL_INCLUDE_DIRS})
    target_link_libraries(test_fst4w_reporter PRIVATE ${CURL_LIBRARIES} pthread)
    add_test(NAME fst4w_reporter COMMAND test_fst4w_reporter)

    add_executable(test_cw_skimmer_replay
        tests/test_cw_skimmer_replay.cpp
    )
    target_include_directories(test_cw_skimmer_replay PRIVATE
        "${UPSTREAM_DIR}"
        ${FFTW3_INCLUDE_DIRS}
    )
    target_link_libraries(test_cw_skimmer_replay PRIVATE libfftw3f.a)
    add_test(
        NAME cw_skimmer_replay
        COMMAND test_cw_skimmer_replay
            "${UPSTREAM_DIR}/unix_env/kiwi.config/samples/CW.test.au"
    )
    find_program(PYTHON3_COMMAND NAMES python3 REQUIRED)
    add_test(
        NAME cw_skimmer_stream_corpus
        COMMAND ${PYTHON3_COMMAND}
            "${UPSTREAM_DIR}/tests/score_cw_skimmer_stream.py"
            --replay $<TARGET_FILE:test_cw_skimmer_replay>
            --corpus "${UPSTREAM_DIR}/tests/fixtures/cw"
    )

    add_executable(test_bayes_hsmm
        tests/test_bayes_hsmm.cpp
    )
    target_include_directories(test_bayes_hsmm PRIVATE "${UPSTREAM_DIR}")

    find_program(NODE_COMMAND NAMES node)
    if(NODE_COMMAND)
        add_test(
            NAME native_mqtt
            COMMAND ${NODE_COMMAND} ${UPSTREAM_DIR}/tests/native_mqtt_test.js
                --binary $<TARGET_FILE:websdr.bin>
        )
        add_test(
            NAME native_update
            COMMAND ${NODE_COMMAND} ${UPSTREAM_DIR}/tests/native_update_test.js
                --binary $<TARGET_FILE:websdr.bin>
        )
        set_tests_properties(native_mqtt native_update PROPERTIES RUN_SERIAL TRUE)
        set_tests_properties(native_update PROPERTIES TIMEOUT 300)
    endif()
endif()

if(ENABLE_HDFL)
    add_dependencies(websdr.bin dumphfdl)
endif(ENABLE_HDFL)

if(ENABLE_ACARS)
    add_dependencies(websdr.bin acarsdec)
endif()

cmake_host_system_information(RESULT _host_name QUERY HOSTNAME)
string(TIMESTAMP CURRENT_YEAR "%Y")
string(TIMESTAMP CURRENT_MONTH_DAY "%m%d")

# Check if the month starts with zero
if (${CURRENT_MONTH_DAY} MATCHES "^0[0-9].*")
    string(SUBSTRING ${CURRENT_MONTH_DAY} 1 3 CURRENT_MONTH_DAY)
endif()

if(WIN32 OR NATIVE_HARNESS)
    set(DIR_DATA ./kiwi.data)
    set(RUNTIME_CFG_DIR "./config")
    set(RUNTIME_SAMPLES_DIR "./config/samples")
else()
    set(DIR_DATA /tmp/kiwi.data)
    set(RUNTIME_CFG_DIR "/root/config")
    set(RUNTIME_SAMPLES_DIR "/media/mmcblk0p1/config/samples")
endif()

# OpenSDR semantic version (encoded monotonically as maj, min*100+patch for update comparison)
set(OPENSDR_VERSION_MAJ 1)
set(OPENSDR_VERSION_MIN 3)
set(OPENSDR_VERSION_PATCH 5)
math(EXPR OPENSDR_VERSION_ENCODED_MIN "${OPENSDR_VERSION_MIN} * 100 + ${OPENSDR_VERSION_PATCH}")

if(NATIVE_HARNESS)
    file(WRITE ${PROJECT_BINARY_DIR}/version.h
        "#pragma once\n"
        "#define VERSION_MAJ ${OPENSDR_VERSION_MAJ}\n"
        "#define VERSION_MIN ${OPENSDR_VERSION_ENCODED_MIN}\n"
        "#define OPENSDR_VERSION_STR \"v${OPENSDR_VERSION_MAJ}.${OPENSDR_VERSION_MIN}.${OPENSDR_VERSION_PATCH}\"\n"
    )
else()
    # Generate a version file based on year and month day
    file(WRITE ${PROJECT_BINARY_DIR}/version.h
        "#pragma once\n"
        "#define VERSION_MAJ ${CURRENT_YEAR}\n"
        "#define VERSION_MIN ${CURRENT_MONTH_DAY}\n"
    )
endif()

target_compile_definitions(websdr.bin PUBLIC
    KIWI KIWISDR
    DIR_CFG="${RUNTIME_CFG_DIR}"
    DIR_SAMPLES="${RUNTIME_SAMPLES_DIR}"
    CFG_PREFIX=""
    DIR_DATA=STRINGIFY\(${DIR_DATA}\)
    BUILD_DIR="${PROJECT_BINARY_DIR}"
    COMPILE_HOST="${_host_name}"
    MONGOOSE_USE_EXTRA_HTTP_HEADERS="Access-Control-Allow-Origin: *"
    EDATA_EMBED

    ${PLATFORM_DEFINES}

    # Enable SSL
    USE_SSL

    # for extensions
    HAVE_DLFCN_H HAVE_MEMORY_H HAVE_STDINT_H HAVE_STDLIB_H HAVE_STRINGS_H
    HAVE_STRING_H STDC_HEADERS HAVE_INTTYPES_H HAVE_SYS_STAT_H
    HAVE_SYS_TYPES_H HAVE_UNISTD_H HAVE_LIBZ
    HFDL AIS
)

if(ENABLE_ACARS)
    if(NATIVE_HARNESS)
        set(ACARSDEC_RUNTIME_BIN "./acarsdec")
    else()
        set(ACARSDEC_RUNTIME_BIN "/media/mmcblk0p1/acarsdec")
    endif()

    target_compile_definitions(websdr.bin PUBLIC
        ACARS
        ACARSDEC_BIN="${ACARSDEC_RUNTIME_BIN}"
    )
endif()

target_compile_options(websdr.bin PUBLIC ${PLATFORM_FLAGS})

# ----------------------- Build FILES embeded
file(GLOB_RECURSE FILES_EMBED_JS RELATIVE ${UPSTREAM_DIR}/web
    ${UPSTREAM_DIR}/web/openwebrx/openwebrx.js
    ${UPSTREAM_DIR}/web/openwebrx/audio.js
    ${UPSTREAM_DIR}/web/openwebrx/ima_adpcm.js
    ${UPSTREAM_DIR}/web/extensions/ext.js

    ${UPSTREAM_DIR}/web/extensions/*.js
    ${UPSTREAM_DIR}/web/pkgs/js/*/*.js
    ${UPSTREAM_DIR}/web/pkgs/w3/w3color.js

    ${UPSTREAM_DIR}/web/kiwi/kiwi.js
    ${UPSTREAM_DIR}/web/kiwi/kiwi_ui.js
    ${UPSTREAM_DIR}/web/kiwi/kiwi_util.js
    ${UPSTREAM_DIR}/web/kiwi/w3_util.js
    ${UPSTREAM_DIR}/web/kiwi/modern_ui.js
    ${UPSTREAM_DIR}/web/kiwi/monitor.js
    ${UPSTREAM_DIR}/web/kiwi/kiwi_map.js

    ${UPSTREAM_DIR}/web/kiwi/admin.js
    ${UPSTREAM_DIR}/web/kiwi/admin_sdr.js
    ${UPSTREAM_DIR}/web/kiwi/mfg.js
    ${UPSTREAM_DIR}/web/kiwi/kiwi_js_load.js

    ${UPSTREAM_DIR}/web/pkgs/js/*.js
    ${UPSTREAM_DIR}/web/pkgs/js/*/*.js
)

file(GLOB_RECURSE FILES_EMBED_CSS RELATIVE ${UPSTREAM_DIR}/web
    ${UPSTREAM_DIR}/web/openwebrx/openwebrx.css
    ${UPSTREAM_DIR}/web/kiwi/kiwi.css
    ${UPSTREAM_DIR}/web/pkgs/w3/w3.css
    ${UPSTREAM_DIR}/web/kiwi/w3_ext.css
    ${UPSTREAM_DIR}/web/kiwi/modern_ui.css
    
    ${UPSTREAM_DIR}/web/extensions/*.css
    ${UPSTREAM_DIR}/web/pkgs/text-security/text-security-disc.css
)

file(GLOB FILES_EMBED_HTML RELATIVE ${UPSTREAM_DIR}/web
    ${UPSTREAM_DIR}/web/openwebrx/index.html
    ${UPSTREAM_DIR}/web/openwebrx/robots.txt
    ${UPSTREAM_DIR}/web/kiwi/ip_blacklist.default.cjson
    ${UPSTREAM_DIR}/web/kiwi/admin.html
    ${UPSTREAM_DIR}/web/kiwi/mfg.html
)

file(GLOB FILES_EMBED_MISC RELATIVE ${UPSTREAM_DIR}/web
    ${UPSTREAM_DIR}/web/extensions/ALE_2G/ALE_nets.cjson
    ${UPSTREAM_DIR}/web/extensions/DRM/stations.cjson
    ${UPSTREAM_DIR}/web/extensions/FAX/FAX_freq_menus.cjson
    ${UPSTREAM_DIR}/web/extensions/FSK/FSK_freq_menus.cjson
    ${UPSTREAM_DIR}/web/extensions/NAVTEX/NAVTEX_freq_menus.cjson
    ${UPSTREAM_DIR}/web/extensions/HFDL/systable.backup.cjson
)

set(FILES_EMBED_FILES ${FILES_EMBED_JS} ${FILES_EMBED_CSS} ${FILES_EMBED_HTML} ${FILES_EMBED_MISC})

LIST(FILTER FILES_EMBED_FILES EXCLUDE REGEX ".*\\.min\\.js(\\.gz)?$")
LIST(FILTER FILES_EMBED_FILES EXCLUDE REGEX ".*\\.min\\.css(\\.gz)?$")
LIST(FILTER FILES_EMBED_FILES EXCLUDE REGEX ".*\\.min\\.html(\\.gz)?$")
LIST(FILTER FILES_EMBED_FILES EXCLUDE REGEX ".*Makefile$")

foreach(file ${FILES_EMBED_FILES})
    # string(REPLACE "openwebrx/" "" target_path "${file}")
    # string(REPLACE "kiwi/gfx/" "gfx/" target_path "${target_path}")
    set(target_path ${file})

    get_filename_component(FOLDER ${target_path} DIRECTORY)
    file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/htdoc/${FOLDER}")

    LIST(APPEND FILES_EMBED_FILES_OUTPUT ${PROJECT_BINARY_DIR}/htdoc/${target_path})
    if(MINIFY_COMMAND AND ${file} MATCHES "\\.css$" AND NOT ${CMAKE_BUILD_TYPE} STREQUAL "Debug")
        add_custom_command(
            OUTPUT ${PROJECT_BINARY_DIR}/htdoc/${target_path}
            DEPENDS ${UPSTREAM_DIR}/web/${file}
            COMMAND ${MINIFY_COMMAND} --type css
                ${UPSTREAM_DIR}/web/${file} # Source file path
                -o ${PROJECT_BINARY_DIR}/htdoc/${target_path} # Destination path in build directory
            COMMENT "Minify CSS ${file} to ${target_path}"
        )
    elseif(MINIFY_COMMAND AND ${file} MATCHES "\\.js$" AND NOT ${CMAKE_BUILD_TYPE} STREQUAL "Debug")
        add_custom_command(
            OUTPUT ${PROJECT_BINARY_DIR}/htdoc/${target_path}
            DEPENDS ${UPSTREAM_DIR}/web/${file}
            COMMAND ${MINIFY_COMMAND} --type js
                ${UPSTREAM_DIR}/web/${file} # Source file path
                -o ${PROJECT_BINARY_DIR}/htdoc/${target_path} # Destination path in build directory
            COMMENT "Minify JS ${file} to ${target_path}"
        )
    elseif(MINIFY_COMMAND AND ${file} MATCHES "\\.html$" AND NOT ${CMAKE_BUILD_TYPE} STREQUAL "Debug")
        add_custom_command(
            OUTPUT ${PROJECT_BINARY_DIR}/htdoc/${target_path}
            DEPENDS ${UPSTREAM_DIR}/web/${file}
            COMMAND ${MINIFY_COMMAND} --type html
                ${UPSTREAM_DIR}/web/${file} # Source file path
                -o ${PROJECT_BINARY_DIR}/htdoc/${target_path} # Destination path in build directory
            COMMENT "Minify html ${file} to ${target_path}"
        )
    else()
        add_custom_command(
            OUTPUT ${PROJECT_BINARY_DIR}/htdoc/${target_path}
            DEPENDS ${UPSTREAM_DIR}/web/${file}
            COMMAND ${CMAKE_COMMAND} -E copy
                ${UPSTREAM_DIR}/web/${file} # Source file path
                ${PROJECT_BINARY_DIR}/htdoc/${target_path} # Destination path in build directory
            COMMENT "Copying ${file} to ${target_path}"
        )
    endif()
endforeach()

file(GLOB FILES_ALWAYS2 RELATIVE ${UPSTREAM_DIR}/web
    ${UPSTREAM_DIR}/web/kiwi/gfx/*.jpg
    ${UPSTREAM_DIR}/web/kiwi/gfx/*.png
    ${UPSTREAM_DIR}/web/kiwi/*.jpg
    ${UPSTREAM_DIR}/web/kiwi/*.png
    ${UPSTREAM_DIR}/web/openwebrx/gfx/*.jpg
    ${UPSTREAM_DIR}/web/openwebrx/gfx/*.png
    ${UPSTREAM_DIR}/web/openwebrx/icons/*.png
    ${UPSTREAM_DIR}/web/openwebrx/favicon.ico
    ${UPSTREAM_DIR}/web/openwebrx/gfx/font-expletus-sans/ExpletusSans-Medium.ttf
)

file(GLOB FILES_ALWAYS RELATIVE ${UPSTREAM_DIR}/web
    ${UPSTREAM_DIR}/web/pkgs/font-awesome/css/*
    ${UPSTREAM_DIR}/web/pkgs/font-awesome/fonts/*
    ${UPSTREAM_DIR}/web/pkgs/text-security/text-security-disc.eot
    ${UPSTREAM_DIR}/web/pkgs/text-security/text-security-disc.svg
    ${UPSTREAM_DIR}/web/pkgs/text-security/text-security-disc.ttf
    ${UPSTREAM_DIR}/web/pkgs/text-security/text-security-disc.woff
)

list(SORT FILES_ALWAYS)
SET(FILES_ALWAYS_FULLPATH ${FILES_ALWAYS})
LIST(TRANSFORM FILES_ALWAYS_FULLPATH PREPEND ${UPSTREAM_DIR}/web/)
add_custom_command(
    COMMAND perl ${UPSTREAM_DIR}/web/mkdata.pl edata_always ${FILES_ALWAYS} > ${CMAKE_BINARY_DIR}/edata_always.cpp
    WORKING_DIRECTORY ${UPSTREAM_DIR}/web
    OUTPUT ${CMAKE_BINARY_DIR}/edata_always.cpp
    DEPENDS ${FILES_ALWAYS_FULLPATH}
    COMMENT "Add files into cpp"
)

list(SORT FILES_ALWAYS2)
SET(FILES_ALWAYS2_FULLPATH ${FILES_ALWAYS2})
LIST(TRANSFORM FILES_ALWAYS2_FULLPATH PREPEND ${UPSTREAM_DIR}/web/)
add_custom_command(
    COMMAND perl ${UPSTREAM_DIR}/web/mkdata.pl edata_always2 ${FILES_ALWAYS2} > ${CMAKE_BINARY_DIR}/edata_always2.cpp
    WORKING_DIRECTORY ${UPSTREAM_DIR}/web
    OUTPUT ${CMAKE_BINARY_DIR}/edata_always2.cpp
    DEPENDS ${FILES_ALWAYS2_FULLPATH}
    COMMENT "Add files into cpp"
)

list(SORT FILES_EMBED_FILES)
add_custom_command(
    COMMAND perl ${UPSTREAM_DIR}/web/mkdata.pl edata_embed ${FILES_EMBED_FILES} > ${CMAKE_BINARY_DIR}/edata_embed.cpp
    WORKING_DIRECTORY ${PROJECT_BINARY_DIR}/htdoc
    OUTPUT ${CMAKE_BINARY_DIR}/edata_embed.cpp
    DEPENDS ${FILES_EMBED_FILES_OUTPUT}
    COMMENT "Add files into cpp"
)

# generate configs
file(GLOB_RECURSE config_FILES RELATIVE ${UPSTREAM_DIR}/unix_env
    ${UPSTREAM_DIR}/unix_env/kiwi.config/*.*
)

foreach(file ${config_FILES})
    string(REPLACE "kiwi.config/" "config/" target_path "${file}")
    string(REPLACE "dist." "" target_path "${target_path}")
    LIST(APPEND FILES_CONFIG_OUTPUT ${PROJECT_BINARY_DIR}/${target_path})
    add_custom_command(
        COMMAND ${CMAKE_COMMAND} -E copy
            ${UPSTREAM_DIR}/unix_env/${file} # Source file path
            ${PROJECT_BINARY_DIR}/${target_path} # Destination path in build directory
        OUTPUT  ${PROJECT_BINARY_DIR}/${target_path}
        DEPENDS ${UPSTREAM_DIR}/unix_env/${file}
        COMMENT "Copying ${file} to build directory"
    )
endforeach()
add_custom_target(copy_config_target DEPENDS ${FILES_CONFIG_OUTPUT})

if(NOT WIN32 AND NOT NATIVE_HARNESS)
    add_custom_command(
        COMMAND ${CMAKE_COMMAND} -E copy
            ${UPSTREAM_DIR}/extensions/DRM/FDK-AAC/lib/arm32/libfdk-aac.so.2.0.1
            ${PROJECT_BINARY_DIR}/libfdk-aac.so
        OUTPUT ${PROJECT_BINARY_DIR}/libfdk-aac.so
        COMMENT "Copying libfdk-aac.so to build directory"
    )
    add_custom_target(copy_libfdk_target DEPENDS ${PROJECT_BINARY_DIR}/libfdk-aac.so)
    add_dependencies(websdr.bin copy_libfdk_target)
endif()

add_dependencies(websdr.bin copy_config_target)

# Function to download the file only if it's outdated or doesn't exist
function(download_if_needed url local_file)
    # Check if the local file exists
    if(EXISTS "${local_file}")
        # Get the local file's modification time
        file(TIMESTAMP "${local_file}" LOCAL_TIMESTAMP)
    else()
        # If it doesn't exist, set LOCAL_TIMESTAMP to a very old time
        set(LOCAL_TIMESTAMP 0)
    endif()

    # Fetch the remote file's modification time
    file(DOWNLOAD "${url}" "${local_file}.tmp" STATUS status)
    list(GET status 0 status_code)
    if(NOT status_code EQUAL 0)
        file(REMOVE "${local_file}.tmp")
        if(EXISTS "${local_file}")
            message(WARNING "Failed to download ${url} (${status}); using existing ${local_file}")
            return()
        endif()
        message(FATAL_ERROR "Failed to download file: ${status}")
    endif()

    file(TIMESTAMP "${local_file}.tmp" REMOTE_TIMESTAMP)

    # Compare timestamps
    if(REMOTE_TIMESTAMP GREATER LOCAL_TIMESTAMP)
        # Only rename if the remote file is newer
        file(RENAME "${local_file}.tmp" "${local_file}")
        message(STATUS "Downloaded new version of the file: ${local_file}")
    else()
        # Clean up the temporary file
        file(REMOVE "${local_file}.tmp")
        message(STATUS "Local file is up to date: ${local_file}")
    endif()
endfunction()

download_if_needed("http://www.eibispace.de/dx/sked-a26.csv" ${PROJECT_BINARY_DIR}/sked-current.csv)

if(WIN32)
    add_executable(eibi_proc ${UPSTREAM_DIR}/pkgs/EiBi/eibi_proc.cpp ${UPSTREAM_DIR}/win32/win_compat.cpp)
    target_link_libraries(eibi_proc PRIVATE ws2_32 iphlpapi bcrypt winmm)
else()
    add_executable(eibi_proc ${UPSTREAM_DIR}/pkgs/EiBi/eibi_proc.cpp)
endif()
target_include_directories(eibi_proc PUBLIC
    "."
    ${PLATFORM_INC}
    "${UPSTREAM_DIR}/"
    "${UPSTREAM_DIR}/support"
    "${UPSTREAM_DIR}/init"
    "${UPSTREAM_DIR}/rx"
    "${UPSTREAM_DIR}/web"
    "${UPSTREAM_DIR}/dev"
    "${UPSTREAM_DIR}/rx/CuteSDR"
    "${UPSTREAM_DIR}/rx/csdr"
    "${UPSTREAM_DIR}/rx/Teensy"
    "${UPSTREAM_DIR}/rx/kiwi"
    "${UPSTREAM_DIR}/rx/wdsp"
    "${UPSTREAM_DIR}/rx/CMSIS"
    "${UPSTREAM_DIR}/rx/fldigi/rsid"
    "${UPSTREAM_DIR}/rx/fldigi"
    "${UPSTREAM_DIR}/net"

    "${UPSTREAM_DIR}/extensions"
    "${UPSTREAM_DIR}/extensions/noise_blank"
    "${UPSTREAM_DIR}/extensions/wspr"
    "${UPSTREAM_DIR}/extensions/DRM"
    "${UPSTREAM_DIR}/extensions/FT8"
    "${UPSTREAM_DIR}/extensions/noise_filter"
    "${UPSTREAM_DIR}/extensions/DRM/dream"
    "${UPSTREAM_DIR}/extensions/DRM/dream/resample"

    "${UPSTREAM_DIR}/pkgs/jsmn"
    "${UPSTREAM_DIR}/pkgs/mongoose"
    "${UPSTREAM_DIR}/pkgs/sha256"
    "${UPSTREAM_DIR}/pkgs/utf8/"
)

add_custom_command(
    COMMAND $<TARGET_FILE:eibi_proc> ${PROJECT_BINARY_DIR}/sked-current.csv ${PROJECT_BINARY_DIR}/EiBi.h
    WORKING_DIRECTORY ${UPSTREAM_DIR}
    OUTPUT ${PROJECT_BINARY_DIR}/EiBi.h
    DEPENDS ${PROJECT_BINARY_DIR}/sked-current.csv eibi_proc
    COMMENT "Add files into cpp"
)
add_custom_target(eibi_gen_target DEPENDS ${PROJECT_BINARY_DIR}/EiBi.h)
add_dependencies(websdr.bin eibi_gen_target)

if(NOT WIN32)
    set(DEBUG_FILE "websdr.dbg")
    set(TARGET_FILE "$<TARGET_FILE:websdr.bin>")

    add_custom_command(
        TARGET websdr.bin POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} --only-keep-debug ${TARGET_FILE} ${DEBUG_FILE}
        COMMAND ${CMAKE_STRIP} ${TARGET_FILE}
        COMMAND ${CMAKE_OBJCOPY} --add-gnu-debuglink=${DEBUG_FILE} ${TARGET_FILE}
        COMMENT "Stripping binary and saving debug symbols"
    )
endif()
