set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/layout.js"
    "${CMAKE_SOURCE_DIR}/vendor/dagre/dagre.min.js")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/layout.js" canvas_policy)
string(REPLACE "export function layoutCanvasGraph" "function layoutCanvasGraph"
    canvas_policy "${canvas_policy}")
string(PREPEND canvas_policy
    "function structuredClone(value) { return JSON.parse(JSON.stringify(value)); }\n")
string(HEX "${canvas_policy}" canvas_policy_hex)
string(REGEX REPLACE "(..)" "0x\\1," canvas_policy_bytes "${canvas_policy_hex}")
file(READ "${CMAKE_SOURCE_DIR}/vendor/dagre/dagre.min.js" canvas_engine_hex HEX)
string(REGEX REPLACE "(..)" "0x\\1," canvas_engine_bytes "${canvas_engine_hex}")
configure_file(layout_sources.h.in layout_sources.h @ONLY)
add_library(morph-canvas-layout STATIC layout.c)
target_include_directories(morph-canvas-layout PUBLIC "${CMAKE_SOURCE_DIR}/src"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(morph-canvas-layout SYSTEM PRIVATE "${quickjs_SOURCE_DIR}")
target_link_libraries(morph-canvas-layout PUBLIC nbase::nbase morph-cjson PRIVATE quickjs)
install(FILES "${CMAKE_SOURCE_DIR}/vendor/dagre/LICENSE"
    "${CMAKE_SOURCE_DIR}/vendor/dagre/dagre.min.js.LEGAL.txt"
    "${CMAKE_SOURCE_DIR}/vendor/dagre/dagre.esm.js.LEGAL.txt"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/morph/licenses/dagre")
