FetchContent_Declare(
        yyjson
        GIT_REPOSITORY https://github.com/ibireme/yyjson.git
        GIT_TAG 0.12.0
)

set(YYJSON_BUILD_TESTS OFF CACHE INTERNAL "")
set(YYJSON_BUILD_FUZZER OFF CACHE INTERNAL "")
set(YYJSON_BUILD_MISC OFF CACHE INTERNAL "")
set(YYJSON_BUILD_DOC OFF CACHE INTERNAL "")
set(YYJSON_INSTALL OFF CACHE INTERNAL "")

FetchContent_MakeAvailable(yyjson)

set_target_properties(yyjson PROPERTIES FOLDER "Thirdparty")
