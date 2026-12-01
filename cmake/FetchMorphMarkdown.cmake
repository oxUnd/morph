include_guard(GLOBAL)
include(FetchContent)

set(MORPH_MARKDOWN_BUILD_TESTS ${BUILD_TESTS} CACHE BOOL "" FORCE)
set(MORPH_MARKDOWN_BUILD_KITTY ON CACHE BOOL "" FORCE)
set(MORPH_MARKDOWN_BUILD_KITTY_DEMO OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
	morph_markdown
	GIT_REPOSITORY https://github.com/oxUnd/morph-markdown.git
	GIT_TAG ba72882ac8671be2a5fd91db89605b561d879954
)
FetchContent_MakeAvailable(morph_markdown)
