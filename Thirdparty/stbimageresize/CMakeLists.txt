FetchContent_Declare(
        nothingsstbimageresize
        GIT_REPOSITORY https://github.com/nothings/stb_image_resize
        GIT_TAG main
)

FetchContent_MakeAvailable(nothingsstbimageresize)

set(STBIMAGERESIZE_SOURCE_DIR ${nothingsstbimageresize_SOURCE_DIR})

project(stbimageresize)
set(STB_SOURCES
        ${STBIMAGERESIZE_SOURCE_DIR}/stb_image_resize2.h
)
add_library(stbimageresize STATIC ${STB_SOURCES})
target_include_directories(stbimageresize
        PUBLIC
        ${STBIMAGERESIZE_SOURCE_DIR}
)
target_compile_definitions(stbimageresize
        PUBLIC
        STB_IMAGE_IMPLEMENTATION
        STB_IMAGE_WRITE_IMPLEMENTATION
        STB_IMAGE_RESIZE_IMPLEMENTATION
)

set_target_properties(stbimageresize PROPERTIES FOLDER "Thirdparty" LINKER_LANGUAGE C)