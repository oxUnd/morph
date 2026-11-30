include_guard(GLOBAL)
include(FetchContent)

set(MORPH_MARKDOWN_BUILD_TESTS ${BUILD_TESTS} CACHE BOOL "" FORCE)
set(MORPH_MARKDOWN_BUILD_KITTY ON CACHE BOOL "" FORCE)
set(MORPH_MARKDOWN_BUILD_KITTY_DEMO OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
	morph_markdown
	GIT_REPOSITORY https://github.com/oxUnd/morph-markdown.git
	GIT_TAG 77f60730f2971304c7858f15f73a86ad6929091e
)
FetchContent_MakeAvailable(morph_markdown)
