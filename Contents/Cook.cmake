# Content cooking: source assets (Contents/SourceAssets) are converted by RunaImport into
# engine-ready glTF with KTX2 textures in <build>/Cooked, then copied next to the runtime
# executable as Resources/Cooked. Re-cooks when the source, its dependencies or RunaImport change.

set(COOK_SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/SourceAssets)
set(COOK_OUTPUT_DIR ${CMAKE_BINARY_DIR}/Cooked)

# cook_gltf(<source in SourceAssets> <output in Cooked> [extra files the source references...])
function(cook_gltf source output)
    add_custom_command(
            OUTPUT ${COOK_OUTPUT_DIR}/${output}
            COMMAND RunaImport ${COOK_SOURCE_DIR}/${source} ${COOK_OUTPUT_DIR}/${output}
            DEPENDS RunaImport ${COOK_SOURCE_DIR}/${source} ${ARGN}
            COMMENT "Cooking ${source}"
            VERBATIM
    )
    set_property(GLOBAL APPEND PROPERTY RUNA_COOKED_FILES ${COOK_OUTPUT_DIR}/${output})
endfunction()

cook_gltf(Floor.gltf Floor.glb ${CMAKE_CURRENT_LIST_DIR}/Resources/Textures/UVCheck.png)

get_property(RUNA_COOKED_FILES GLOBAL PROPERTY RUNA_COOKED_FILES)
add_custom_target(CookContent DEPENDS ${RUNA_COOKED_FILES})
set_target_properties(CookContent PROPERTIES FOLDER "Programs")
add_dependencies(Runa CookContent)

add_custom_command(TARGET Runa POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${COOK_OUTPUT_DIR} "$<TARGET_FILE_DIR:Runa>/Resources/Cooked"
        COMMENT "Copying cooked content to .exe dir"
)
