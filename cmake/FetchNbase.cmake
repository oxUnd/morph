include(FetchContent)

if(NOT TARGET nbase::nbase)
	set(NB_BUILD_SHARED OFF)
	set(NB_BUILD_TESTS OFF)
	set(NB_BUILD_EXAMPLES OFF)
	set(NB_BUILD_BENCHMARKS OFF)
	set(NB_BUILD_FUZZERS OFF)
	# Morph uses nbase for HTTP, including streaming and multipart uploads.
	set(NB_WITH_HTTP ON)

	# Populate the source first so we can exclude the dependency's install rules.
	FetchContent_Declare(
		nbase
		GIT_REPOSITORY https://codeberg.org/oxund/nothing.git
		GIT_TAG 93e57eeb4855b262f5f5f1c702570c2d55972504
		SOURCE_SUBDIR include
	)
	FetchContent_MakeAvailable(nbase)

	find_package(Git REQUIRED)
	set(nbase_patches
		"${CMAKE_CURRENT_LIST_DIR}/../vendor/patches/nbase-posix-process-group-race.patch")
	if(CYGWIN)
		list(APPEND nbase_patches
			"${CMAKE_CURRENT_LIST_DIR}/../vendor/patches/nbase-cygwin-executable-path.patch")
	endif()

	file(REAL_PATH "${nbase_SOURCE_DIR}" nbase_checkout)
	get_filename_component(nbase_parent "${nbase_checkout}" DIRECTORY)
	set(nbase_git "${CMAKE_COMMAND}" -E env
		--unset=GIT_DIR --unset=GIT_WORK_TREE --unset=GIT_COMMON_DIR --unset=GIT_PREFIX
		"GIT_CEILING_DIRECTORIES=${nbase_parent}"
		"${GIT_EXECUTABLE}" -C "${nbase_checkout}")
	foreach(nbase_patch IN LISTS nbase_patches)
		execute_process(
			COMMAND ${nbase_git} apply --reverse --check "${nbase_patch}"
			RESULT_VARIABLE nbase_patch_applied OUTPUT_QUIET ERROR_QUIET)
		if(NOT nbase_patch_applied EQUAL 0)
			execute_process(
				COMMAND ${nbase_git} apply "${nbase_patch}"
				COMMAND_ERROR_IS_FATAL ANY)
		endif()
	endforeach()

	add_subdirectory("${nbase_SOURCE_DIR}" "${nbase_BINARY_DIR}" EXCLUDE_FROM_ALL)
	# Native extension test modules also link this static library on ELF platforms.
	set_target_properties(nbase PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
