# Basis Universal: KTX2 / Basis texture compression.
# Its own CMakeLists changes global compiler flags, so only the sources are fetched
# (SOURCE_SUBDIR points to a folder that does not exist) and two targets are defined here:
#   basisu_transcoder  runtime: reads KTX2 and transcodes to GPU formats (BC7, RGBA8...); uses the engine's zstd
#   basisu_encoder     tools only (importer, tests): encodes KTX2; includes its own transcoder and zstd.
# Never link both into the same executable.

FetchContent_Declare(
        basisu
        GIT_REPOSITORY https://github.com/BinomialLLC/basis_universal.git
        GIT_TAG v2_50
        SOURCE_SUBDIR do-not-add-subdirectory
)
FetchContent_MakeAvailable(basisu)

set(BASISU_DIR ${basisu_SOURCE_DIR})
find_package(Threads REQUIRED)

# ---------------------------------------------------------------- transcoder (runtime)
add_library(basisu_transcoder STATIC ${BASISU_DIR}/transcoder/basisu_transcoder.cpp)
target_include_directories(basisu_transcoder SYSTEM PUBLIC ${BASISU_DIR})
target_compile_definitions(basisu_transcoder PUBLIC
        BASISD_SUPPORT_KTX2=1
        BASISD_SUPPORT_KTX2_ZSTD=1
        # formats no desktop/mobile target of the engine uses
        BASISD_SUPPORT_PVRTC1=0
        BASISD_SUPPORT_PVRTC2=0
        BASISD_SUPPORT_ATC=0
        BASISD_SUPPORT_FXT1=0
)
target_link_libraries(basisu_transcoder PRIVATE zstd::libzstd)
if(NOT MSVC)
    target_compile_options(basisu_transcoder PRIVATE -w)
endif()
# Written for C++17; the project-wide C++23 breaks its SSE helpers.
set_target_properties(basisu_transcoder PROPERTIES FOLDER "Thirdparty/basisu" CXX_STANDARD 17)

# ---------------------------------------------------------------- encoder (tools)
set(BASISU_ENCODER_SOURCES
        encoder/basisu_backend.cpp
        encoder/basisu_basis_file.cpp
        encoder/basisu_comp.cpp
        encoder/basisu_enc.cpp
        encoder/basisu_etc.cpp
        encoder/basisu_frontend.cpp
        encoder/basisu_gpu_texture.cpp
        encoder/basisu_pvrtc1_4.cpp
        encoder/basisu_resampler.cpp
        encoder/basisu_resample_filters.cpp
        encoder/basisu_ssim.cpp
        encoder/basisu_uastc_enc.cpp
        encoder/basisu_bc7e_scalar.cpp
        encoder/basisu_dds_export.cpp
        encoder/basisu_bc7enc.cpp
        encoder/jpgd.cpp
        encoder/basisu_kernels_sse.cpp
        encoder/basisu_bc15_spmd.cpp
        encoder/basisu_bc15_spmd_sse.cpp
        encoder/basisu_opencl.cpp
        encoder/pvpngreader.cpp
        encoder/basisu_uastc_hdr_4x4_enc.cpp
        encoder/basisu_astc_hdr_6x6_enc.cpp
        encoder/basisu_astc_hdr_common.cpp
        encoder/basisu_astc_ldr_common.cpp
        encoder/basisu_astc_ldr_encode.cpp
        encoder/basisu_astc_ldr_fencode.cpp
        encoder/basisu_xbc7_encode.cpp
        encoder/basisu_tinyexr.cpp
        transcoder/basisu_transcoder.cpp
        zstd/zstd.c
)
list(TRANSFORM BASISU_ENCODER_SOURCES PREPEND ${BASISU_DIR}/)

add_library(basisu_encoder STATIC ${BASISU_ENCODER_SOURCES})
target_include_directories(basisu_encoder SYSTEM PUBLIC ${BASISU_DIR})
target_compile_definitions(basisu_encoder PUBLIC
        BASISD_SUPPORT_KTX2=1
        BASISD_SUPPORT_KTX2_ZSTD=1
        BASISU_SUPPORT_OPENCL=0
        BASISU_SUPPORT_ASTCENC=0
        BASISU_DISABLE_ANDROID_ASTC_DECOMP=1
)
target_link_libraries(basisu_encoder PUBLIC Threads::Threads)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    target_compile_definitions(basisu_encoder PUBLIC BASISU_SUPPORT_SSE=1)
    if(NOT MSVC)
        target_compile_options(basisu_encoder PRIVATE -msse4.1)
    endif()
else()
    target_compile_definitions(basisu_encoder PUBLIC BASISU_SUPPORT_SSE=0)
endif()

if(NOT MSVC)
    # Encoding is unbearably slow unoptimized, so the encoder is always optimized.
    target_compile_options(basisu_encoder PRIVATE -w -O2 -fno-strict-aliasing)
endif()
# Written for C++17; the project-wide C++23 breaks its SSE helpers.
set_target_properties(basisu_encoder PROPERTIES FOLDER "Thirdparty/basisu" CXX_STANDARD 17)
