FetchContent_Declare(
        cgltf
        GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
        GIT_TAG v1.15
)

FetchContent_MakeAvailable(cgltf)

set(CGLTF_SOURCE_DIR ${cgltf_SOURCE_DIR})

# Compile the implementation once, in its own translation unit,
# instead of defining CGLTF_IMPLEMENTATION in every file that includes cgltf.h
set(CGLTF_IMPL_FILE ${CMAKE_CURRENT_BINARY_DIR}/cgltf_impl.c)
file(WRITE ${CGLTF_IMPL_FILE} "#define CGLTF_IMPLEMENTATION\n#include <cgltf.h>\n")

add_library(cgltf STATIC ${CGLTF_IMPL_FILE})
target_include_directories(cgltf
        PUBLIC
        ${CGLTF_SOURCE_DIR}
)

set_target_properties(cgltf PROPERTIES FOLDER "Thirdparty" LINKER_LANGUAGE C)
