include(GoogleTest)

find_package(Threads REQUIRED)

set(TEST_SOURCES
	test_stability.cpp
	test_cleanup.cpp
	cleanup_probe.c
	test_hooks.cpp
	test_error.cpp
	error_macro_probe.c
	test_log.cpp
	test_state_ownership.cpp
	test_file.cpp
	test_database.cpp
	test_database_options.cpp
	test_scheduled_task.cpp
	test_cli_setup.cpp
	test_prompt_template.cpp
	test_config.cpp
	test_model_aliases.cpp
	test_permission.cpp
	test_config_validate.cpp
	test_credits.cpp
	test_session.cpp
	test_history_inspection.cpp
	test_checkpoint_store.cpp
	test_checkpoint_recovery.cpp
	test_memory.cpp
	test_runtime_query.cpp
	test_input_reference.cpp
	test_runtime_mcp.cpp
	test_runtime.cpp
	test_runtime_client.cpp
	test_runtime_services.cpp
	test_runtime_agents.cpp
	test_runtime_skill_checkpoint.cpp
	test_session_title.cpp
	test_recap.cpp
	test_runtime_internal.cpp
	test_runtime_sync.cpp
	test_runtime_execute.cpp
	test_cli_rewind.cpp
	test_runtime_output.cpp
	test_dynamic_tools.cpp
	test_tool.cpp
	test_tool_ownership.cpp
	test_file_read.cpp
	test_file_list.cpp
	test_plan.cpp
	test_patch.cpp
	test_apply_patch_codex.cpp
	test_context.cpp
	test_environment_context.cpp
	test_project_context.cpp
	test_tokenizer.cpp
	test_model_tokens.cpp
	test_model_ownership.cpp
	test_compress.cpp
	test_react.cpp
	test_tool_concurrency.cpp
	test_guardrail.cpp
	test_react_stream.cpp
	test_agent_turn.cpp
	test_sse.cpp
	test_http.cpp
	test_image.cpp
	test_video.cpp
	test_audio.cpp
	test_skill.cpp
	test_sync.cpp
	test_bash_parse.cpp
	test_exec_process.cpp
	test_monitor.cpp
	test_util_containers.cpp
	test_render.cpp
	test_mcp.cpp
	test_mcp_protocol.cpp
	test_mcp_interaction.cpp
	test_ask_user.cpp
	test_sandbox.cpp
	test_tool_context.cpp
	test_request_permissions.cpp
	test_agent_control.cpp
	test_agent_event_batching.cpp
	test_agent_budget_verification.cpp
	test_agent_plan_control.cpp
	test_agent_child_runtime.cpp
	test_ext.cpp
	test_extension_host.cpp
	test_event.cpp
	test_agent_ui.cpp
	test_cli_share.cpp
	test_cli_copy.cpp
	test_cli_list.cpp
	test_cli_mcp_tree.cpp
	test_cli_presentation.cpp
	test_cli_retained_widgets.cpp
	test_cli_input_focus.cpp
	test_cli_retained_media.cpp
	test_cli_subagents.cpp
	cli_agents_browser_fixture.c
	test_cli_selector.cpp
	test_cli_model.cpp
	test_cli_transcript_model.cpp
	test_cli_files.cpp
	test_cli_diff.cpp
	test_cli_terminal.cpp
	test_cli_ui.cpp
	test_utf8.cpp
	test_kitty_protocol.cpp
	test_fastcgi_security.cpp
	test_fastcgi_admin.cpp
	test_fastcgi_usage.cpp
	test_fastcgi_feedback.cpp
	test_fastcgi_shares.cpp
	test_fastcgi_session_store.cpp
	${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/security.c
	${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/presentation/response_feedback.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_store_lifecycle.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_models.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_store.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_admin.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_usage.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_feedback.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_shares.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_file_tags.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_uploads.c
    ${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_invitations.c
    ${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_users.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_quota.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_artifacts.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_sessions.c
	${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/event_store.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_canvas.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_canvas_board.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_canvas_operation.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_canvas_resources.c
	${CMAKE_SOURCE_DIR}/src/persistence/orm/fcgi_tokens.c
)

add_library(morph-orm-fixtures STATIC ${CMAKE_SOURCE_DIR}/src/persistence/orm/test_fixture.c)
target_link_libraries(morph-orm-fixtures PUBLIC morph-db PRIVATE nothing_orm::sqlite)
add_executable(morph-tests ${TEST_SOURCES})
add_library(morph-ext-context-probe MODULE ../exts/context-probe/probe.c)
target_include_directories(morph-ext-context-probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(morph-ext-context-probe PRIVATE morph-ext-sdk nbase::nbase morph-cjson)
set_target_properties(morph-ext-context-probe PROPERTIES
	PREFIX "" OUTPUT_NAME "probe" SUFFIX ".so"
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ext-context-probe")
configure_file(../exts/context-probe/manifest.toml ext-context-probe/manifest.toml COPYONLY)
add_library(morph-ext-legacy-probe MODULE fixtures/legacy-native/upper.c)
target_link_libraries(morph-ext-legacy-probe PRIVATE nbase::nbase)
set_target_properties(morph-ext-legacy-probe PROPERTIES
	PREFIX "" OUTPUT_NAME "upper" SUFFIX ".so"
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ext-legacy-probe")
configure_file(../exts/demo-upper/manifest.toml ext-legacy-probe/manifest.toml COPYONLY)
add_library(morph-ext-upper-probe MODULE ../exts/demo-upper/upper.c)
target_link_libraries(morph-ext-upper-probe PRIVATE morph-ext-sdk nbase::nbase morph-cjson)
set_target_properties(morph-ext-upper-probe PROPERTIES
	PREFIX "" OUTPUT_NAME "upper" SUFFIX ".so"
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ext-upper-probe")
configure_file(../exts/demo-upper/manifest.toml ext-upper-probe/manifest.toml COPYONLY)
add_dependencies(morph-tests morph-ext-upper-probe)
add_dependencies(morph-tests morph-ext-context-probe morph-ext-legacy-probe)
target_compile_definitions(morph-tests PRIVATE
	MORPH_TEST_CONTEXT_EXTENSION_DIR="${CMAKE_CURRENT_BINARY_DIR}/ext-context-probe"
	MORPH_TEST_LEGACY_EXTENSION_DIR="${CMAKE_CURRENT_BINARY_DIR}/ext-legacy-probe")
target_compile_definitions(morph-tests PRIVATE
	MORPH_TEST_UPPER_EXTENSION_DIR="${CMAKE_CURRENT_BINARY_DIR}/ext-upper-probe")
add_executable(morph-agent-eval-runner agent_eval_runner.c)
target_include_directories(morph-agent-eval-runner PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(morph-agent-eval-runner PRIVATE morph-exec)
set_target_properties(morph-agent-eval-runner PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
add_library(morph-error-release-probe OBJECT error_macro_probe.c)
target_include_directories(morph-error-release-probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(morph-error-release-probe PRIVATE nbase::nbase)
target_compile_options(morph-error-release-probe PRIVATE -UDEBUG -DNDEBUG)
target_compile_definitions(morph-error-release-probe PRIVATE
	error_probe_return=error_release_probe_return
	error_probe_set=error_release_probe_set
	error_probe_errno=error_release_probe_errno
	error_probe_without_context=error_release_probe_without_context
	error_probe_wide=error_release_probe_wide
	error_probe_local_name=error_release_probe_local_name
	error_probe_assignment=error_release_probe_assignment)
target_sources(morph-tests PRIVATE $<TARGET_OBJECTS:morph-error-release-probe>)
set_target_properties(morph-tests PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}
)
add_dependencies(morph-tests morph-data)
if(TARGET morph-fastcgi)
	# The runtime bridge and Canvas execution depend on the FastCGI file services.
	target_sources(morph-tests PRIVATE
		test_fastcgi_auth.cpp
		test_fastcgi_runtime.cpp
		test_fastcgi_canvas.cpp
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/agent_bridge.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/adapters/turn_events.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/presentation/media_refs.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/presentation/session_title.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/canvas_tools.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/canvas_actions.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/media_info.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/thumbnail.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/canvas_run_document.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/canvas_execution.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/canvas_execution_tools.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/auth.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/fcgi_io.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/handlers/files.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/handlers/file_operations.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/handlers/file_upload_session.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/handlers/file_mentions.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/file_journal.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/file_tools.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/file_worker.c
		${CMAKE_SOURCE_DIR}/src/sapi/fastcgi/services/video_clip.c)
	get_directory_property(test_fcgi_libraries DIRECTORY ${CMAKE_SOURCE_DIR}/src/sapi/fastcgi
		DEFINITION FCGI_LIBRARIES)
	target_link_directories(morph-tests PRIVATE $<TARGET_PROPERTY:morph-fastcgi,LINK_DIRECTORIES>)
	target_link_libraries(morph-tests PRIVATE blake3 morph-canvas-layout ${test_fcgi_libraries})
	target_include_directories(morph-tests PRIVATE
		$<TARGET_PROPERTY:morph-fastcgi,INCLUDE_DIRECTORIES>)
endif()

target_include_directories(morph-tests PRIVATE
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/agent
	${CMAKE_SOURCE_DIR}/src/agent/tools
	${CMAKE_SOURCE_DIR}/src/sandbox
	${CMAKE_SOURCE_DIR}/src/ext
	${CMAKE_SOURCE_DIR}/src/ipc
	${CMAKE_SOURCE_DIR}/src/models
	${CMAKE_SOURCE_DIR}/src/http
	${CMAKE_SOURCE_DIR}/src/render
	${CMAKE_SOURCE_DIR}/src/skill
	${CMAKE_SOURCE_DIR}/src/mcp
	${CMAKE_SOURCE_DIR}/src/event
	${CMAKE_SOURCE_DIR}/src/agent_ui
	${CMAKE_SOURCE_DIR}/src/sapi/fastcgi
)

get_target_property(MORPH_TEST_NBASE_SOURCE_DIR nbase::nbase SOURCE_DIR)
target_compile_definitions(morph-tests PRIVATE
	MORPH_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
	MORPH_TEST_NBASE_INCLUDE_DIR="${MORPH_TEST_NBASE_SOURCE_DIR}/include"
)

target_link_libraries(morph-tests PRIVATE
	morph-cli
	morph-orm-fixtures
	nothing_orm::sqlite
	GTest::gtest_main
)

if(APPLE)
	target_link_libraries(morph-tests PRIVATE "-framework IOSurface" "-framework CoreFoundation")
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
set(MORPH_TEST_TIMEOUT_SECONDS 120 CACHE STRING "Per-case watchdog deadline in seconds")
if(NOT MORPH_TEST_TIMEOUT_SECONDS MATCHES "^[1-9][0-9]*$")
	message(FATAL_ERROR "MORPH_TEST_TIMEOUT_SECONDS must be a positive integer")
endif()
math(EXPR morph_ctest_timeout "${MORPH_TEST_TIMEOUT_SECONDS} + 20")
if(Python3_Interpreter_FOUND AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.29)
	set_property(TARGET morph-tests PROPERTY TEST_LAUNCHER
		${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/test_watchdog.py
		--timeout ${MORPH_TEST_TIMEOUT_SECONDS}
		--output-root ${CMAKE_BINARY_DIR}/concurrency/watchdog --)
endif()
gtest_discover_tests(morph-tests PROPERTIES TIMEOUT ${morph_ctest_timeout})

add_executable(morph-concurrency-probe concurrency_probe.c)
target_link_libraries(morph-concurrency-probe PRIVATE nbase::nbase)
set_target_properties(morph-concurrency-probe PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})

if(Python3_Interpreter_FOUND)
	add_test(NAME concurrency_diagnostics
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_concurrency_diagnostics.py
			--probe $<TARGET_FILE:morph-concurrency-probe>)
	set_tests_properties(concurrency_diagnostics PROPERTIES TIMEOUT 90)
	set(concurrency_mode native)
	set(concurrency_probe_options)
	if(ENABLE_TSAN)
		set(concurrency_mode tsan)
		set(concurrency_probe_options --tsan
			--output-root ${CMAKE_BINARY_DIR}/concurrency/tsan-selfcheck)
	elseif(ENABLE_HELGRIND_TESTS)
		set(concurrency_mode helgrind)
		set(concurrency_probe_options --helgrind)
	endif()
	add_custom_target(check-concurrency
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_concurrency_diagnostics.py
			--probe $<TARGET_FILE:morph-concurrency-probe> ${concurrency_probe_options}
		COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check_concurrency.py
			--binary $<TARGET_FILE:morph-tests> --mode ${concurrency_mode}
			--output-root ${CMAKE_BINARY_DIR}/concurrency/${concurrency_mode}
		DEPENDS morph-tests morph-concurrency-probe USES_TERMINAL)
endif()

if(ENABLE_TSAN)
	if(NOT Python3_Interpreter_FOUND)
		message(FATAL_ERROR "TSan regression checks require Python 3")
	endif()
	add_test(NAME concurrency_tsan_detector
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_concurrency_diagnostics.py
			--probe $<TARGET_FILE:morph-concurrency-probe> --tsan
			--output-root ${CMAKE_BINARY_DIR}/concurrency/tsan-selfcheck)
	set_tests_properties(concurrency_tsan_detector PROPERTIES TIMEOUT 60)
endif()

if(ENABLE_HELGRIND_TESTS)
	if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT Python3_Interpreter_FOUND)
		message(FATAL_ERROR "ENABLE_HELGRIND_TESTS requires Linux and Python 3")
	endif()
	find_program(MORPH_VALGRIND_EXECUTABLE valgrind REQUIRED)
	add_test(NAME concurrency_helgrind_detector
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_concurrency_diagnostics.py
			--probe $<TARGET_FILE:morph-concurrency-probe> --helgrind)
	set_tests_properties(concurrency_helgrind_detector PROPERTIES TIMEOUT 90)
	add_test(NAME concurrency_helgrind
		COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check_concurrency.py
			--binary $<TARGET_FILE:morph-tests> --mode helgrind --timeout 120
			--output-root ${CMAKE_BINARY_DIR}/concurrency/helgrind)
	set_tests_properties(concurrency_helgrind PROPERTIES TIMEOUT 1800)
endif()

if(MORPH_TEST_POSTGRESQL_URL)
	if(NOT ENABLE_POSTGRESQL)
		message(FATAL_ERROR "MORPH_TEST_POSTGRESQL_URL requires ENABLE_POSTGRESQL=ON")
	endif()

	set(postgresql_support_sources ${TEST_SOURCES})
	list(FILTER postgresql_support_sources INCLUDE REGEX
		"/src/sapi/fastcgi/|/src/persistence/orm/fcgi_")
	add_executable(morph-postgresql-tests test_postgresql.cpp test_postgresql_import.cpp
		test_postgresql_outcome.cpp
		${postgresql_support_sources})
	target_include_directories(morph-postgresql-tests PRIVATE
		${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/sapi/fastcgi)
	target_link_libraries(morph-postgresql-tests PRIVATE morph-cli
		morph-orm-fixtures nothing_orm::core GTest::gtest_main)
	set_target_properties(morph-postgresql-tests PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
	add_test(NAME postgresql_integration COMMAND morph-postgresql-tests)
	set_tests_properties(postgresql_integration PROPERTIES TIMEOUT 300
		ENVIRONMENT "MORPH_TEST_POSTGRESQL_URL=${MORPH_TEST_POSTGRESQL_URL}")
endif()

# PTY integration driver uses the production CLI with a disposable database.
add_executable(morph-cli-pty-driver cli_pty_driver.c cli_agents_browser_fixture.c)
target_include_directories(morph-cli-pty-driver PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(morph-cli-pty-driver PRIVATE morph-cli)
set_target_properties(morph-cli-pty-driver PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}
)

add_executable(morph-setup-pty-driver cli_setup_pty_driver.c)
target_link_libraries(morph-setup-pty-driver PRIVATE morph-cli)
set_target_properties(morph-setup-pty-driver PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}
)

add_executable(morph-mathjax-ownership-tests test_mathjax_ownership.cpp)
target_link_libraries(morph-mathjax-ownership-tests PRIVATE GTest::gtest_main mathjax)
add_test(NAME mathjax_parser_ownership COMMAND morph-mathjax-ownership-tests)

add_executable(morph-file-write-tests
	${CMAKE_SOURCE_DIR}/exts/file-write/test_file_write.c
	${CMAKE_SOURCE_DIR}/exts/file-write/file_write.c)
target_include_directories(morph-file-write-tests PRIVATE
	${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/vendor)
target_link_libraries(morph-file-write-tests PRIVATE morph-tools)
set_target_properties(morph-file-write-tests PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
add_test(NAME file_write_extension COMMAND morph-file-write-tests)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
	if(APPLE AND Python3_VERSION VERSION_GREATER_EQUAL "3.11")
		add_test(NAME macos_app_launcher
			COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/macos/tests/test_macos_launcher.py)
		set_tests_properties(macos_app_launcher PROPERTIES TIMEOUT 120)
	endif()

	add_test(NAME cli_shortcuts_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_shortcuts_pty.py
			$<TARGET_FILE:morph-cli-pty-driver> $<TARGET_FILE:morph-setup-pty-driver>)
	set_tests_properties(cli_shortcuts_pty_integration PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_files_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_files_pty.py
			$<TARGET_FILE:morph-cli-pty-driver> $<TARGET_FILE:morph>)
	set_tests_properties(cli_files_pty_integration PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_files_split_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_files_split_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_files_split_pty_integration PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_diff_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_diff_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_diff_pty_integration PROPERTIES TIMEOUT 90)
	set(cli_wheel_scroll_step 1)
	if(WIN32 OR CYGWIN)
		set(cli_wheel_scroll_step 3)
	endif()

	add_test(NAME cli_scroll_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_scroll_pty.py
			$<TARGET_FILE:morph> ${cli_wheel_scroll_step})
	set_tests_properties(cli_scroll_pty_integration PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
	if(UNIX AND Python3_VERSION VERSION_GREATER_EQUAL "3.9")
		add_test(NAME ext_skill_scaffold
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_ext_scaffold.py
				--skill ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_DATADIR}/morph/skills/morph-ext-development
				--public-include ${CMAKE_SOURCE_DIR}/include
				--cc ${CMAKE_C_COMPILER})
		set_tests_properties(ext_skill_scaffold PROPERTIES TIMEOUT 90)
	endif()
	if(UNIX AND Python3_VERSION VERSION_GREATER_EQUAL "3.11")
		add_test(NAME multi_agent_task_evaluation
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/eval_multi_agents.py
				--driver $<TARGET_FILE:morph> --output
				${CMAKE_CURRENT_BINARY_DIR}/multi-agent-evaluation.json)
		set_tests_properties(multi_agent_task_evaluation PROPERTIES TIMEOUT 90)
		add_test(NAME multi_agent_evaluation_regressions
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_agent_task_evaluation.py
				--driver $<TARGET_FILE:morph>
				--runner $<TARGET_FILE:morph-agent-eval-runner>)
		set_tests_properties(multi_agent_evaluation_regressions PROPERTIES TIMEOUT 90)
	endif()
	add_test(NAME source_control_flow_conventions
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_source_control_flow.py)
	add_test(NAME source_naming_conventions
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_source_naming.py)
	add_test(NAME fastcgi_boundary_conventions
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_fastcgi_boundary.py)
	add_test(NAME orm_boundary_conventions
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_orm_boundary.py)
	add_dependencies(morph-tests morph-session-sync-audit)
	add_test(NAME session_sync_audit
		COMMAND ${CMAKE_COMMAND} -E env
			"MORPH_SESSION_SYNC_AUDIT_BINARY=$<TARGET_FILE:morph-session-sync-audit>"
			${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_session_sync_audit.py)
	set_tests_properties(session_sync_audit PROPERTIES TIMEOUT 30)
	add_test(NAME nbase_usage_conventions
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_nbase_usage.py)
	add_test(NAME js_runner_host_io_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_js_runner_host_io.py
			$<TARGET_FILE:morph-js-runner>)
	set_tests_properties(js_runner_host_io_integration PROPERTIES TIMEOUT 30)
	add_test(NAME cli_application_layout_conventions
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_application_layout.py
			"${nothing_tui_SOURCE_DIR}")
	if(UNIX)
		add_test(NAME cli_sessions_pty_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_cli_sessions_pty.py
				$<TARGET_FILE:morph>)
		set_tests_properties(cli_sessions_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 150)
		add_test(NAME cli_resync_pty_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_cli_resync_pty.py
				$<TARGET_FILE:morph>)
		set_tests_properties(cli_resync_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 90)
		add_test(NAME cli_page_layout_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_page_layout_pty.py
				$<TARGET_FILE:morph>)
		set_tests_properties(cli_page_layout_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 150)
		add_test(NAME cli_retained_chat_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_retained_chat_pty.py
				$<TARGET_FILE:morph-cli-pty-driver> $<TARGET_FILE:morph>)
		set_tests_properties(cli_retained_chat_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 150)
		add_test(NAME cli_native_media_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_native_media_pty.py
				$<TARGET_FILE:morph-cli-pty-driver>)
		set_tests_properties(cli_native_media_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 90)
		add_test(NAME cli_mcp_lifecycle_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_mcp_lifecycle_pty.py
				$<TARGET_FILE:morph-cli-pty-driver> $<TARGET_FILE:morph>)
		set_tests_properties(cli_mcp_lifecycle_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 90)
		add_test(NAME cli_mcp_interaction_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_mcp_interaction_pty.py
				$<TARGET_FILE:morph>)
		set_tests_properties(cli_mcp_interaction_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 90)
		add_test(NAME cli_mcp_catalog_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_mcp_catalog_pty.py
				$<TARGET_FILE:morph-cli-pty-driver> $<TARGET_FILE:morph>)
		set_tests_properties(cli_mcp_catalog_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 90)
		add_test(NAME cli_command_responsiveness_pty_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_cli_command_responsiveness_pty.py
				$<TARGET_FILE:morph>)
		set_tests_properties(cli_command_responsiveness_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 120)
		add_test(NAME cli_resume_scale_pty_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_cli_resume_scale_pty.py
				$<TARGET_FILE:morph>)
		set_tests_properties(cli_resume_scale_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 120)
	endif()
	if(UNIX)
		add_test(NAME cli_agents_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_agents_pty.py
				$<TARGET_FILE:morph-cli-pty-driver>)
		set_tests_properties(cli_agents_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 90)
		add_test(NAME cli_subagents_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_subagents_pty.py
				$<TARGET_FILE:morph-cli-pty-driver>)
		set_tests_properties(cli_subagents_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 120)
		add_test(NAME cli_multimodel_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_multimodel_pty.py
				$<TARGET_FILE:morph>)
		set_tests_properties(cli_multimodel_pty_integration PROPERTIES TIMEOUT 120)
		add_test(NAME cli_model_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_model_pty.py
				$<TARGET_FILE:morph-cli-pty-driver>)
		set_tests_properties(cli_model_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 90)
		add_test(NAME cli_composer_panel_anchor_pty_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_cli_composer_panel_anchor_pty.py
				$<TARGET_FILE:morph-cli-pty-driver>)
		set_tests_properties(cli_composer_panel_anchor_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 60)
		add_test(NAME cli_permissions_pty_integration
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_permissions_pty.py
				$<TARGET_FILE:morph-cli-pty-driver>)
		set_tests_properties(cli_permissions_pty_integration PROPERTIES
			SKIP_RETURN_CODE 77 TIMEOUT 90)
	endif()
endif()
if(ENABLE_GLOBAL_STATE_AUDIT)
	if(NOT Python3_Interpreter_FOUND)
		message(FATAL_ERROR "Global state audit requires Python 3")
	endif()
	add_test(NAME global_state_audit
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_SOURCE_DIR}/scripts/audit_global_state.py
			--build-dir ${CMAKE_BINARY_DIR})
	set_tests_properties(global_state_audit PROPERTIES TIMEOUT 600)
	add_test(NAME global_state_audit_selftest
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_global_state_audit.py)
endif()
if(Python3_Interpreter_FOUND AND UNIX)
	if(TARGET morph-fastcgi)
		add_test(NAME mock_media_provider
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_SOURCE_DIR}/scripts/mock-server/test_server.py)
		add_test(NAME fastcgi_mock_media_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_SOURCE_DIR}/scripts/mock-server/test_agent.py
				$<TARGET_FILE:morph-fastcgi>)
		set_tests_properties(mock_media_provider fastcgi_mock_media_integration
			PROPERTIES TIMEOUT 60)
		add_test(NAME fastcgi_ask_user_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_fastcgi_ask_user.py
				$<TARGET_FILE:morph-fastcgi>)
		set_tests_properties(fastcgi_ask_user_integration PROPERTIES TIMEOUT 45)
		add_test(NAME fastcgi_streams_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_fastcgi_streams.py
				$<TARGET_FILE:morph-fastcgi>)
		set_tests_properties(fastcgi_streams_integration PROPERTIES TIMEOUT 60)
		add_test(NAME fastcgi_turn_control_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_fastcgi_queue.py
				$<TARGET_FILE:morph-fastcgi>)
		set_tests_properties(fastcgi_turn_control_integration PROPERTIES TIMEOUT 45)
		add_test(NAME fastcgi_agents_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_fastcgi_agents.py
				$<TARGET_FILE:morph-fastcgi>)
		set_tests_properties(fastcgi_agents_integration PROPERTIES TIMEOUT 45)
		add_test(NAME fastcgi_jobs_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_fastcgi_jobs.py
				$<TARGET_FILE:morph-fastcgi>)
		set_tests_properties(fastcgi_jobs_integration PROPERTIES TIMEOUT 45)
		add_test(NAME fastcgi_api_integration
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/test_fastcgi_api.py
				$<TARGET_FILE:morph-fastcgi>)
		set_tests_properties(fastcgi_api_integration PROPERTIES TIMEOUT 90)
	endif()
	add_test(NAME cli_snapshot
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_snapshot.py)
	set_tests_properties(cli_snapshot PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 10)
	add_test(NAME macos_mcp_adapter
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_macos_mcp_adapter.py)
	add_test(NAME cli_manage_integration
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_cli_manage.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_manage_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 120)
	add_test(NAME cli_options_integration
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_cli_options.py
			$<TARGET_FILE:morph>)
	add_test(NAME cli_setup_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_setup_pty.py
			$<TARGET_FILE:morph-setup-pty-driver> $<TARGET_FILE:morph>
			"${MORPH_TEST_NBASE_SOURCE_DIR}/include/nb/err.h")
	set_tests_properties(cli_setup_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 150)
endif()
if(Python3_Interpreter_FOUND AND UNIX)
	add_test(NAME cli_application_pty_integration
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_cli_application_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_application_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 45)
	add_test(NAME cli_select_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_select_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_select_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_approval_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_approval_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_approval_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_active_resize_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_active_resize_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_active_resize_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 60)
	add_test(NAME cli_mcp_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_mcp_pty.py
			$<TARGET_FILE:morph-cli-pty-driver> $<TARGET_FILE:morph>)
	set_tests_properties(cli_mcp_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 60)
	add_test(NAME cli_mcp_overlay_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_mcp_overlay_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_mcp_overlay_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 120)
	add_test(NAME cli_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	add_test(NAME cli_share_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_share_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_share_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_tree_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_tree_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_tree_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 30)
	add_test(NAME cli_slash_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_slash_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_slash_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 45)
	add_test(NAME cli_ext_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_ext_pty.py
			$<TARGET_FILE:morph-cli-pty-driver> $<TARGET_FILE:morph>)
	set_tests_properties(cli_ext_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_external_io_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_external_io_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_external_io_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_native_restore_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_native_restore_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_native_restore_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 60)
	add_test(NAME cli_completion_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_completion_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_completion_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 60)
	add_test(NAME cli_hooks_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_hooks_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_hooks_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_hooks_execution_pty_integration
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_cli_hooks_execution_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_hooks_execution_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 45)
	add_test(NAME cli_truncation_pty_integration
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_cli_truncation_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_truncation_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 60)
	add_test(NAME cli_hooks_startup_pty_integration
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_cli_hooks_startup_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_hooks_startup_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 45)
	add_test(NAME cli_resume_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_resume_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_resume_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_resume_history_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_resume_history_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_resume_history_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 120)
	add_test(NAME cli_exit_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_exit_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_exit_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_copy_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_copy_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_copy_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_mouse_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_mouse_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_mouse_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_retained_panels_pty_integration
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_cli_retained_panels_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_retained_panels_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 60)
	add_test(NAME cli_transcript_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_transcript_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_transcript_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 150)
	add_test(NAME cli_transcript_layout_pty_integration
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_cli_transcript_layout_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_transcript_layout_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_transcript_keys_pty_integration
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/test_cli_transcript_keys_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_transcript_keys_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 60)
	add_test(NAME cli_tool_output_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_tool_output_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_tool_output_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_history_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_history_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_history_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_image_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_image_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	add_test(NAME cli_memory_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_memory_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	add_test(NAME cli_reasoning_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_reasoning_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_reasoning_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 60)
	add_test(NAME cli_jobs_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_jobs_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_jobs_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_monitor_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_monitor_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_monitor_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 180)
	add_test(NAME cli_reconnect_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_reconnect_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_reconnect_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 150)
	add_test(NAME cli_cancel_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_cancel_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_cancel_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 45)
	add_test(NAME cli_recap_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_recap_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_recap_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_recap_composer_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_recap_composer_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_recap_composer_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 120)
	add_test(NAME cli_recap_live_composer_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_recap_composer_pty.py
			$<TARGET_FILE:morph-cli-pty-driver> --live)
	set_tests_properties(cli_recap_live_composer_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 120)
	add_test(NAME cli_reflow_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_reflow_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_reflow_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 120)
	add_test(NAME cli_footer_geometry_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_footer_geometry_pty.py
			$<TARGET_FILE:morph-cli-pty-driver>)
	set_tests_properties(cli_footer_geometry_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 60)
	add_test(NAME cli_activity_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_activity_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_activity_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 120)
	add_test(NAME cli_turn_question_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_turn_question_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_turn_question_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 120)
	add_test(NAME cli_empty_session_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_empty_session_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_empty_session_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	add_test(NAME cli_composer_cleanup_pty_integration
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_cli_composer_cleanup_pty.py
			$<TARGET_FILE:morph>)
	set_tests_properties(cli_composer_cleanup_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	set_tests_properties(cli_memory_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	set_tests_properties(cli_image_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
	set_tests_properties(cli_pty_integration PROPERTIES
		SKIP_RETURN_CODE 77 TIMEOUT 90)
endif()

# Opt-in measurements; this executable never runs as a correctness test.
add_executable(morph-nbase-migration-bench EXCLUDE_FROM_ALL bench_nbase_migration.c)
target_link_libraries(morph-nbase-migration-bench PRIVATE
	morph-models morph-http nbase::nbase)
set_target_properties(morph-nbase-migration-bench PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})

add_executable(morph-memory-usage-bench EXCLUDE_FROM_ALL bench_memory_usage.c)
target_link_libraries(morph-memory-usage-bench PRIVATE morph-cli)
set_target_properties(morph-memory-usage-bench PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
