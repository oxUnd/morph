add_library(morph-bpe STATIC bpe.c)
target_include_directories(morph-bpe PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(morph-bpe PUBLIC nbase::nbase morph-app-data)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/sources.list")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/sources.list" MORPH_AGENT_SOURCES)
add_library(morph-agent STATIC ${MORPH_AGENT_SOURCES})

target_include_directories(morph-agent PUBLIC
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_SOURCE_DIR}/src
)
target_include_directories(morph-agent SYSTEM PRIVATE
	${MORPH_CMARK_SOURCE_DIR}/src ${MORPH_CMARK_BINARY_DIR}/src)
target_link_libraries(morph-agent PUBLIC
	nbase::nbase morph-cjson morph-permission morph-prompt morph-db morph-session morph-persistence
	morph-models morph-config morph-http morph-event morph-ipc morph-bpe morph-terminal
	morph-media libcmark-gfm_static Threads::Threads)

add_subdirectory(tools)
