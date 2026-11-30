# ImGuizmo: translate/rotate/scale gizmos drawn with ImGui. Editor only.
# No recent release tag, so a reviewed commit is pinned.
FetchContent_Declare(
        imguizmo
        GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
        GIT_TAG 5b473bc30438dc128520b90b688745bca85c4a91
        SOURCE_SUBDIR do-not-add-subdirectory
)
FetchContent_MakeAvailable(imguizmo)

add_library(imguizmo STATIC ${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp)
target_include_directories(imguizmo PUBLIC ${imguizmo_SOURCE_DIR}/src)
target_link_libraries(imguizmo PUBLIC imgui)
if(NOT MSVC)
    target_compile_options(imguizmo PRIVATE -w)
endif()
set_target_properties(imguizmo PROPERTIES FOLDER "Thirdparty")
