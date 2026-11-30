# Engine tests: small executables that exercise modules without opening a window or a GPU device.
# Run with: ctest --test-dir Build/<OS>/<Config> --output-on-failure

add_executable(RunaAssetTests AssetTests.cpp)
target_include_directories(RunaAssetTests PRIVATE ${CMAKE_SOURCE_DIR}/Source)
target_link_libraries(RunaAssetTests PRIVATE SDL3-static cgltf yyjson glm-header-only)
set_target_properties(RunaAssetTests PROPERTIES FOLDER "Tests")

add_test(NAME AssetTests
        COMMAND RunaAssetTests ${CMAKE_SOURCE_DIR}/Contents/Resources/Cube/cube.glb ${CMAKE_CURRENT_BINARY_DIR}/AssetTestOutput)

# Texture pipeline: encoder (tool side) + KTX2 decoder (runtime side), without a GPU.
add_executable(RunaTextureTests TextureTests.cpp)
target_include_directories(RunaTextureTests PRIVATE ${CMAKE_SOURCE_DIR}/Source)
target_link_libraries(RunaTextureTests PRIVATE SDL3-static cgltf yyjson glm-header-only stb basisu_encoder)
set_target_properties(RunaTextureTests PROPERTIES FOLDER "Tests")

add_test(NAME TextureTests COMMAND RunaTextureTests ${CMAKE_CURRENT_BINARY_DIR}/TextureTestOutput)

# Scene math: transform decomposition and selection ray casts.
add_executable(RunaSceneTests SceneTests.cpp)
target_include_directories(RunaSceneTests PRIVATE ${CMAKE_SOURCE_DIR}/Source)
target_link_libraries(RunaSceneTests PRIVATE SDL3-static cgltf yyjson glm-header-only)
set_target_properties(RunaSceneTests PROPERTIES FOLDER "Tests")

add_test(NAME SceneTests COMMAND RunaSceneTests ${CMAKE_SOURCE_DIR}/Contents/Resources/Cube/cube.glb)
