find_package(Git REQUIRED)
file(REAL_PATH "${quickjs_SOURCE_DIR}" _morph_quickjs_source)
get_filename_component(_morph_quickjs_parent "${_morph_quickjs_source}" DIRECTORY)
set(_morph_quickjs_patch
    "${CMAKE_CURRENT_LIST_DIR}/../vendor/patches/quickjs-opcode-unsigned-pack.patch")
set(_morph_quickjs_git "${CMAKE_COMMAND}" -E env
    --unset=GIT_DIR --unset=GIT_WORK_TREE --unset=GIT_COMMON_DIR --unset=GIT_PREFIX
    "GIT_CEILING_DIRECTORIES=${_morph_quickjs_parent}"
    "${GIT_EXECUTABLE}" -C "${_morph_quickjs_source}")
execute_process(COMMAND ${_morph_quickjs_git} apply --reverse --check "${_morph_quickjs_patch}"
    RESULT_VARIABLE _morph_quickjs_applied OUTPUT_QUIET ERROR_QUIET)
if(NOT _morph_quickjs_applied EQUAL 0)
    execute_process(COMMAND ${_morph_quickjs_git} apply --check "${_morph_quickjs_patch}"
        RESULT_VARIABLE _morph_quickjs_applicable OUTPUT_QUIET ERROR_QUIET)
    if(NOT _morph_quickjs_applicable EQUAL 0)
        message(FATAL_ERROR "QuickJS opcode patch does not match the pinned source. "
            "Review vendor/patches/quickjs-opcode-unsigned-pack.patch.")
    endif()
    execute_process(COMMAND ${_morph_quickjs_git} apply "${_morph_quickjs_patch}"
        COMMAND_ERROR_IS_FATAL ANY)
endif()
