cmake_minimum_required(VERSION 3.20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL
    "Generate compilation commands for clangd and analysis tools")
project(morph LANGUAGES C CXX VERSION 0.5.3)

# Modern linkers can resolve static archives independent of their command-line
# position. Let CMake remove duplicate dependencies using that capability.
if(POLICY CMP0156)
    cmake_policy(SET CMP0156 NEW)
endif()
if(POLICY CMP0179)
    cmake_policy(SET CMP0179 NEW)
endif()
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.31)
    set(CMAKE_LINK_LIBRARIES_STRATEGY REORDER_FREELY)
endif()

include(GNUInstallDirs)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(CheckCSourceCompiles)
check_c_source_compiles("\
#if !defined(__GNUC__) && !defined(__clang__)
#error scope cleanup is required
#endif
static void cleanup_probe(int *value) {
    (void)value;
}
int main(void) {
    int value __attribute__((__cleanup__(cleanup_probe))) = 0;
    return value;
}" MORPH_HAS_SCOPE_CLEANUP)
if(NOT MORPH_HAS_SCOPE_CLEANUP)
    message(FATAL_ERROR "morph requires GCC/Clang cleanup attribute support")
endif()

set(CMAKE_C_FLAGS_DEBUG "-g -O0 -DDEBUG")
set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")

option(ENABLE_GLOBAL_STATE_AUDIT "Check static storage with libclang" OFF)
if(ENABLE_GLOBAL_STATE_AUDIT)
	set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

option(BUILD_TESTS "Build tests" ON)
option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer (separate from ASan/UBSan)" OFF)
option(ENABLE_HELGRIND_TESTS "Register Linux Helgrind concurrency checks" OFF)
option(BUILD_FASTCGI "Build FastCGI front-end (morph-fastcgi)" OFF)
option(ENABLE_POSTGRESQL "Build PostgreSQL database support" OFF)
set(MORPH_TEST_POSTGRESQL_URL "" CACHE STRING "Isolated PostgreSQL integration test URL")

if(ENABLE_HELGRIND_TESTS AND NOT BUILD_TESTS)
	message(FATAL_ERROR "ENABLE_HELGRIND_TESTS requires BUILD_TESTS=ON")
endif()

if(ENABLE_HELGRIND_TESTS AND (ENABLE_ASAN OR ENABLE_TSAN))
	message(FATAL_ERROR "Helgrind and sanitizers require separate build directories")
endif()

if(ENABLE_ASAN AND ENABLE_TSAN)
	message(FATAL_ERROR "ENABLE_ASAN and ENABLE_TSAN require separate build directories")
endif()

if(ENABLE_TSAN)
	if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" OR
	   NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
		message(FATAL_ERROR "ENABLE_TSAN requires GCC or Clang for C and C++")
	endif()
	add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
	add_link_options(-fsanitize=thread)
endif()

if(ENABLE_ASAN)
	set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fsanitize=address -fsanitize=undefined -fno-omit-frame-pointer")
	set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=address -fsanitize=undefined -fno-omit-frame-pointer")
	set(CMAKE_LINKER_FLAGS "${CMAKE_LINKER_FLAGS} -fsanitize=address -fsanitize=undefined")
endif()

find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(PkgConfig REQUIRED)

if(NOT TARGET SQLite3::SQLite3 AND TARGET SQLite::SQLite3)
    add_library(SQLite3::SQLite3 ALIAS SQLite::SQLite3)
endif()

pkg_check_modules(FREETYPE REQUIRED freetype2)
pkg_check_modules(HARFBUZZ REQUIRED harfbuzz)
include(cmake/JsMediaDependencies.cmake)
morph_find_js_media_dependencies()

include(FetchContent)

if(POLICY CMP0169)
	cmake_policy(SET CMP0169 OLD)
endif()

FetchContent_Declare(
	quickjs
	URL https://bellard.org/quickjs/quickjs-2026-06-04.tar.xz
	DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_Populate(quickjs)
include(cmake/ApplyQuickJsPatch.cmake)

FetchContent_Declare(
	wasm3
	URL https://github.com/wasm3/wasm3/archive/refs/tags/v0.5.0.tar.gz
	DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_Populate(wasm3)
set(BUILD_WASI "none" CACHE STRING "Wasm3 WASI implementation" FORCE)
add_subdirectory(${wasm3_SOURCE_DIR}/source ${wasm3_BINARY_DIR}/source
	EXCLUDE_FROM_ALL)

FetchContent_Declare(
	blake3
	URL https://github.com/BLAKE3-team/BLAKE3/archive/refs/tags/1.8.5.tar.gz
	DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_Populate(blake3)

FetchContent_Declare(
	tree_sitter
	URL https://github.com/tree-sitter/tree-sitter/archive/refs/tags/v0.25.10.tar.gz
	DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_Populate(tree_sitter)

FetchContent_Declare(
	tree_sitter_bash
	URL https://github.com/tree-sitter/tree-sitter-bash/archive/refs/tags/v0.25.1.tar.gz
	DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_Populate(tree_sitter_bash)

add_library(tree-sitter-core STATIC
	${tree_sitter_SOURCE_DIR}/lib/src/lib.c
)
target_include_directories(tree-sitter-core
	PUBLIC ${tree_sitter_SOURCE_DIR}/lib/include
	PRIVATE ${tree_sitter_SOURCE_DIR}/lib/src
)
target_compile_options(tree-sitter-core PRIVATE
	-Wno-conversion
	-Wno-sign-conversion
	-Wno-shadow
	-Wno-unused-parameter
	-Wno-pedantic
)

add_library(tree-sitter-bash STATIC
	${tree_sitter_bash_SOURCE_DIR}/src/parser.c
	${tree_sitter_bash_SOURCE_DIR}/src/scanner.c
)
target_include_directories(tree-sitter-bash
	PUBLIC ${tree_sitter_bash_SOURCE_DIR}/bindings/c
	PRIVATE ${tree_sitter_bash_SOURCE_DIR}/src
)
target_compile_options(tree-sitter-bash PRIVATE
	-Wno-conversion
	-Wno-sign-conversion
	-Wno-shadow
	-Wno-unused-parameter
	-Wno-unused-function
	-Wno-pedantic
)
target_link_libraries(tree-sitter-bash PUBLIC tree-sitter-core)

add_library(blake3 STATIC
	${blake3_SOURCE_DIR}/c/blake3.c
	${blake3_SOURCE_DIR}/c/blake3_dispatch.c
	${blake3_SOURCE_DIR}/c/blake3_portable.c
)
target_include_directories(blake3 PUBLIC
	${blake3_SOURCE_DIR}/c
)
target_compile_definitions(blake3 PRIVATE
	BLAKE3_NO_SSE2
	BLAKE3_NO_SSE41
	BLAKE3_NO_AVX2
	BLAKE3_NO_AVX512
	BLAKE3_USE_NEON=0
)

add_library(quickjs STATIC
	${quickjs_SOURCE_DIR}/quickjs.c
	${quickjs_SOURCE_DIR}/libregexp.c
	${quickjs_SOURCE_DIR}/libunicode.c
	${quickjs_SOURCE_DIR}/cutils.c
	${quickjs_SOURCE_DIR}/quickjs-libc.c
	${quickjs_SOURCE_DIR}/dtoa.c
)
target_include_directories(quickjs PUBLIC
	${quickjs_SOURCE_DIR}
)
target_compile_definitions(quickjs PRIVATE
	_GNU_SOURCE
	CONFIG_VERSION="2026-06-04"
)
target_compile_options(quickjs PRIVATE
	-Wno-conversion
	-Wno-sign-conversion
	-Wno-shadow
	-Wno-unused-parameter
	-Wno-unused-function
	-Wno-implicit-fallthrough
	-Wno-pedantic
)
if(CYGWIN)
	# QuickJS uses Cygwin's allocator size API without including its declaration.
	target_compile_options(quickjs PRIVATE -include malloc.h)
endif()
target_link_libraries(quickjs PUBLIC m pthread)
if(NOT APPLE)
	target_link_libraries(quickjs PUBLIC dl)
endif()

include(cmake/ApplyMathJaxPatch.cmake)
add_library(mathjax STATIC
        vendor/mathjax-c/src/api.c
        vendor/mathjax-c/src/ast/node.c
        vendor/mathjax-c/src/ast/factory.c
        vendor/mathjax-c/src/ast/visitor.c
        vendor/mathjax-c/src/font/font.c
        vendor/mathjax-c/src/font/metrics.c
        vendor/mathjax-c/src/font/stix_data.c
        vendor/mathjax-c/src/render/bitmap.c
        vendor/mathjax-c/src/render/draw.c
        vendor/mathjax-c/src/kitty/kitty.c
        vendor/mathjax-c/src/layout/box.c
        vendor/mathjax-c/src/layout/math.c
        vendor/mathjax-c/src/layout/scripts.c
        vendor/mathjax-c/src/layout/fractions.c
        vendor/mathjax-c/src/layout/radicals.c
        vendor/mathjax-c/src/layout/matrix.c
        vendor/mathjax-c/src/layout/spacing.c
        vendor/mathjax-c/src/parser/lexer.c
        vendor/mathjax-c/src/parser/parser.c
        vendor/mathjax-c/src/parser/macros.c
        vendor/mathjax-c/src/parser/symbols.c
        vendor/mathjax-c/src/parser/environments.c
)
target_include_directories(mathjax PUBLIC
        ${CMAKE_SOURCE_DIR}/vendor/mathjax-c/include
        ${CMAKE_SOURCE_DIR}/vendor/mathjax-c/src/third_party
        ${FREETYPE_INCLUDE_DIRS}
        ${HARFBUZZ_INCLUDE_DIRS}
)
target_link_directories(mathjax PUBLIC
        ${FREETYPE_LIBRARY_DIRS}
        ${HARFBUZZ_LIBRARY_DIRS}
)
target_link_libraries(mathjax PUBLIC
        ${FREETYPE_LIBRARIES}
        ${HARFBUZZ_LIBRARIES}
        m
)
if(APPLE)
        # Upstream mathjax-c uses sprintf; isolate SDK deprecation diagnostics.
        target_compile_options(mathjax PRIVATE -Wno-deprecated-declarations)
        find_library(CORE_TEXT CoreText)
        find_library(CORE_GRAPHICS CoreGraphics)
        if(CORE_TEXT AND CORE_GRAPHICS)
                target_link_libraries(mathjax PRIVATE
                        ${CORE_TEXT}
                        ${CORE_GRAPHICS}
                )
        endif()
endif()

set(MORPH_MATHJAX_DIR "${CMAKE_SOURCE_DIR}/vendor/mathjax-c" CACHE PATH
    "MathJax source used by morph and its Markdown renderer" FORCE)
include(cmake/FetchMorphMarkdown.cmake)
include(cmake/FixCmarkGfm.cmake)

# Keep strict adapter warnings while treating upstream headers as external.
FetchContent_GetProperties(cmark-gfm
	SOURCE_DIR MORPH_CMARK_SOURCE_DIR
	BINARY_DIR MORPH_CMARK_BINARY_DIR)
target_include_directories(morph-markdown-render SYSTEM PRIVATE
	${MORPH_CMARK_SOURCE_DIR}/src
	${MORPH_CMARK_SOURCE_DIR}/extensions
	${MORPH_CMARK_BINARY_DIR}/src)

add_compile_options(
	$<$<COMPILE_LANGUAGE:C>:-Wall>
	$<$<COMPILE_LANGUAGE:C>:-Wextra>
	$<$<COMPILE_LANGUAGE:C>:-Wpedantic>
	$<$<COMPILE_LANGUAGE:C>:-Wshadow>
	$<$<COMPILE_LANGUAGE:C>:-Wconversion>
	$<$<COMPILE_LANG_AND_ID:C,Clang,AppleClang>:-Wno-gnu-zero-variadic-macro-arguments>
)

install(DIRECTORY ${CMAKE_SOURCE_DIR}/misc/share/
	DESTINATION ${CMAKE_INSTALL_DATADIR}/morph/share
	FILES_MATCHING PATTERN "*.css" PATTERN "*.js")

add_custom_target(morph-data ALL
	COMMAND ${CMAKE_COMMAND} -E make_directory
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/fonts
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/tiktoken
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/skills
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/prompts
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/scripts
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		${CMAKE_SOURCE_DIR}/scripts/macos_mcp_adapter.py
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/scripts/macos_mcp_adapter.py
	COMMAND ${CMAKE_COMMAND} -E copy_directory
		${CMAKE_SOURCE_DIR}/misc/share
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/share
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		${CMAKE_SOURCE_DIR}/misc/morph-logo.png
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/morph-logo.png
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		${CMAKE_SOURCE_DIR}/vendor/mathjax-c/fonts/STIXTwoMath-Regular.ttf
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/fonts/
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		${CMAKE_SOURCE_DIR}/vendor/tiktoken/cl100k_base.tiktoken
		${CMAKE_SOURCE_DIR}/vendor/tiktoken/o200k_base.tiktoken
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/tiktoken/
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		${CMAKE_SOURCE_DIR}/docs/morph.txt
		${CMAKE_SOURCE_DIR}/docs/morph-fastcgi.txt
		${CMAKE_SOURCE_DIR}/docs/web-maintenance.md
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/
	COMMAND ${CMAKE_COMMAND} -E copy_directory
		${CMAKE_SOURCE_DIR}/skills
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/skills
	COMMAND ${CMAKE_COMMAND} -E make_directory
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/skills/morph-ext-development/references
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		${CMAKE_SOURCE_DIR}/docs/extension-development.md
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/skills/morph-ext-development/references/development.md
	COMMAND ${CMAKE_COMMAND} -E rm -f
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/skills/.DS_Store
	COMMAND ${CMAKE_COMMAND} -E copy_directory
		${CMAKE_SOURCE_DIR}/prompts
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/prompts
	COMMAND ${CMAKE_COMMAND} -E rm -f
		${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/prompts/.DS_Store
	COMMENT "Staging morph runtime data"
)

# Load nbase before its dependents so they share the same library.
include(cmake/FetchNbase.cmake)
include(cmake/FetchNothingOrm.cmake)

set(MORPH_NOTHING_TUI_SOURCE_DIR "" CACHE PATH "Optional local nothing-tui source checkout")
set(NT_BUILD_SAMPLES OFF)
set(NT_BUILD_TESTS OFF)
set(NT_INSTALL OFF)
set(NT_STB_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vendor")
set(NT_STB_RESIZE_TARGET morph-media)

# A cache from an older build may still contain the old sibling-directory default.
if(MORPH_NOTHING_TUI_SOURCE_DIR AND
   NOT MORPH_NOTHING_TUI_SOURCE_DIR STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/../nothing-tui")
	set(nothing_tui_SOURCE_DIR "${MORPH_NOTHING_TUI_SOURCE_DIR}")
	add_subdirectory("${nothing_tui_SOURCE_DIR}" nothing-tui EXCLUDE_FROM_ALL)
else()
	# Populate the pinned framework before configuring its targets.
	FetchContent_Declare(
		nothing_tui
		GIT_REPOSITORY https://codeberg.org/oxund/nothing-tui.git
		GIT_TAG 54273016f9e4414cfc1672935703f24fd19e4835
		SOURCE_SUBDIR include
	)
	FetchContent_MakeAvailable(nothing_tui)
	add_subdirectory("${nothing_tui_SOURCE_DIR}" "${nothing_tui_BINARY_DIR}" EXCLUDE_FROM_ALL)
endif()

add_library(morph-ext-sdk INTERFACE)
target_include_directories(morph-ext-sdk INTERFACE
	$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
	$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/morph
	DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT ext-sdk)

add_subdirectory(vendor)
add_subdirectory(src)

install(FILES
	${CMAKE_SOURCE_DIR}/vendor/tiktoken/cl100k_base.tiktoken
	${CMAKE_SOURCE_DIR}/vendor/tiktoken/o200k_base.tiktoken
	DESTINATION ${CMAKE_INSTALL_DATADIR}/morph/tiktoken
)
install(FILES
	${CMAKE_SOURCE_DIR}/vendor/mathjax-c/fonts/STIXTwoMath-Regular.ttf
	DESTINATION ${CMAKE_INSTALL_DATADIR}/morph/fonts
)
install(FILES
	${CMAKE_SOURCE_DIR}/misc/morph-logo.png
	${CMAKE_SOURCE_DIR}/docs/morph.txt
	${CMAKE_SOURCE_DIR}/docs/morph-fastcgi.txt
	${CMAKE_SOURCE_DIR}/docs/web-maintenance.md
	DESTINATION ${CMAKE_INSTALL_DATADIR}/morph
)
install(DIRECTORY ${CMAKE_SOURCE_DIR}/skills/
	DESTINATION ${CMAKE_INSTALL_DATADIR}/morph/skills
	PATTERN ".DS_Store" EXCLUDE
)
install(FILES ${CMAKE_SOURCE_DIR}/docs/extension-development.md
	DESTINATION ${CMAKE_INSTALL_DATADIR}/morph/skills/morph-ext-development/references
	RENAME development.md
)
install(DIRECTORY ${CMAKE_SOURCE_DIR}/prompts/
	DESTINATION ${CMAKE_INSTALL_DATADIR}/morph/prompts
	PATTERN ".DS_Store" EXCLUDE
)
install(FILES ${CMAKE_SOURCE_DIR}/scripts/macos_mcp_adapter.py
	DESTINATION ${CMAKE_INSTALL_DATADIR}/morph/scripts
)
if(BUILD_TESTS)
	enable_testing()
	FetchContent_Declare(
		googletest
		GIT_REPOSITORY https://github.com/google/googletest.git
		GIT_TAG        v1.14.0
		DOWNLOAD_EXTRACT_TIMESTAMP TRUE
	)
	FetchContent_MakeAvailable(googletest)
	add_subdirectory(tests)
endif()
