# Engine tests: small executables that exercise modules without opening a window or a GPU device.
# Run with: ctest --test-dir Build/<OS>/<Config> --output-on-failure

add_executable(RunaAssetTests AssetTests.cpp)
target_include_directories(RunaAssetTests PRIVATE ${CMAKE_SOURCE_DIR}/Source)
target_link_libraries(RunaAssetTests PRIVATE SDL3-static cgltf yyjson glm-header-only)
set_target_properties(RunaAssetTests PROPERTIES FOLDER "Tests")

add_test(NAME AssetTests
        COMMAND RunaAssetTests ${CMAKE_SOURCE_DIR}/Contents/Resources/Cube/cube.glb ${CMAKE_CURRENT_BINARY_DIR}/AssetTestOutput)

