add_library(morph-cli STATIC
	# Application
	application.c

	# Application models
	models/subagents.c
	models/composer.c
	models/agents.c
	models/jobs.c
	models/transcript.c
	models/files.c

	# Page controllers
	pages/approval.c
	pages/choice_dialog.c
	pages/confirmation.c
	pages/chat.c
	pages/history.c
	pages/hooks.c
	pages/jobs.c
	pages/memory.c
	pages/mcp_status.c
	pages/subagents.c
	pages/model.c
	pages/permissions.c
	pages/question.c
	pages/resume.c
	pages/rewind.c
	pages/turn_details.c
	pages/setup/controls.c
	pages/setup/wizard.c

	# Application components
	components/page_layout.c
	components/setup_form.c
	components/agents_browser.c
	components/banner.c
	components/catalog.c
	components/empty_state.c
	components/disclosure.c
	components/selector.c
	components/question_form.c
	components/composer.c
	components/activity.c
	components/chat_dock.c
	components/turn_question.c
	components/status_bar.c
	components/shortcut_hint.c
	components/sidebar_notice.c
	components/command.c
	components/message.c
	components/mcp_report.c
	components/mcp_status.c
	components/media.c
	components/rich_document.c
	components/tool_call.c
	components/list.c
	components/notice.c
	components/plan.c
	components/recap.c
	components/report.c
	components/file_browser.c
	components/file_viewer.c
	components/workspace_sidebar.c
	components/diff_browser.c

	# Commands
	commands/agents.c
	commands/ext.c
	commands/files.c
	commands/hooks.c
	commands/input.c
	commands/jobs.c
	commands/mcp.c
	commands/mcp_manage.c
	commands/media.c
	commands/memory.c
	commands/model.c
	commands/options.c
	commands/permissions.c
	commands/registry.c
	commands/rewind.c
	commands/runtime.c
	commands/session.c
	commands/share.c
	commands/skill.c
	commands/skills_manage.c
	commands/sync.c
	commands/tasks.c

	# Application services
	services/agents.c
	services/checkpoints.c
	services/composer.c
	services/command_job.c
	services/configuration/config.c
	services/configuration/mcp.c
	services/configuration/model.c
	services/configuration/role.c
	services/event_queue.c
	services/file_preview.c
	services/git_diff.c
	services/management.c
	services/memory.c
	services/model_selection.c
	services/processes.c
	services/permissions.c
	services/recap.c
	services/scheduler.c
	services/session_restore.c
	services/sessions.c
	services/share_store.c
	services/skill_store.c
	services/transcript.c
	services/turn.c

	# Platform and protocol adapters
	adapters/clipboard/clipboard.c
	adapters/clipboard/dib.c
	adapters/input/callbacks.c
	adapters/input/cancel.c
	adapters/input/focus.c
	adapters/input/reader.c
	adapters/input/state.c
	adapters/media/asset.c
	adapters/media/image_loader.c
	adapters/media/image_probe.c
	adapters/input/confirm.c
	adapters/media/renderer.c
	adapters/protocol/interaction.c
	adapters/runtime/events.c
	adapters/runtime/dispatch.c
	adapters/runtime/observer.c
	adapters/runtime/video_tasks.c
	adapters/system/open.c

	# Application presentation
	presentation/banner.c
	presentation/model_options.c
	presentation/feed_block.c
	presentation/feed.c
	presentation/list.c
	presentation/notice.c
	presentation/shortcuts.c
	presentation/setup.c
	presentation/panel.c
	presentation/plan.c
	presentation/shell_style.c
	presentation/subagents.c
	presentation/transcript.c
	presentation/transcript_details.c
	presentation/agent_tools.c
	presentation/about.c
	presentation/diagnostics.c
	presentation/history.c
	presentation/markdown.c
	presentation/messages.c
	presentation/mcp_tree.c
	presentation/notifications.c
	presentation/output.c
	presentation/recap.c
	presentation/command_output.c
	presentation/catalog.c
	presentation/composer_footer.c
	presentation/confirm.c
	presentation/agents.c
	presentation/jobs.c
	presentation/presenter.c
	presentation/rewind.c
	presentation/tool_preview.c
	presentation/diff.c
	presentation/terminal_text.c
	presentation/skill_tree.c
	presentation/tree.c
	presentation/work_status.c
	presentation/activity.c
	presentation/turn_question.c
	presentation/share.c

)
if(NOT TARGET morph-markdown-html)
	message(FATAL_ERROR "morph CLI requires MORPH_MARKDOWN_BUILD_HTML=ON")
endif()
add_dependencies(morph-cli morph-data)
target_include_directories(morph-cli PUBLIC
	${CMAKE_SOURCE_DIR}/src
)
pkg_check_modules(CLI_WEBP REQUIRED IMPORTED_TARGET libwebp)
pkg_check_modules(CLI_FFI REQUIRED IMPORTED_TARGET libffi)
target_link_libraries(morph-cli PRIVATE PkgConfig::CLI_FFI)
target_link_libraries(morph-cli PRIVATE libcmark-gfm_static)
target_link_libraries(morph-cli PUBLIC PkgConfig::CLI_WEBP)
target_compile_definitions(morph-cli PUBLIC MORPH_VERSION="${PROJECT_VERSION}")
target_link_libraries(morph-cli PUBLIC
	morph-runtime
	nbase::nbase morph-cjson
	nothing-tui::nothing-tui
	morph-terminal
	morph-db
	morph-agent
	morph-http
	morph-models
	morph-config
	morph-session
	morph-credits
	morph-render
	MorphMarkdown::Kitty
	morph-markdown-render
	morph-markdown-html
	morph-skill
	morph-tools
	morph-ext
	morph-mcp
	morph-ipc
	morph-app-data
	morph-media
	morph-sandbox
	morph-event
	morph-agent-ui
	morph-sync
	blake3
)
if(CYGWIN OR WIN32)
	# Win32 clipboard APIs used by adapters/clipboard/clipboard.c.
	target_compile_definitions(morph-cli PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
	target_link_libraries(morph-cli PUBLIC user32 gdi32)
endif()

add_executable(morph main.c)
set_target_properties(morph PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}
)
target_include_directories(morph PRIVATE
	${CMAKE_SOURCE_DIR}/src
)
target_link_libraries(morph PRIVATE morph-cli)
add_dependencies(morph morph-data)
if(CYGWIN)
	# The configuration includes path arrays larger than Cygwin's 2 MiB stack.
	target_link_options(morph PRIVATE "LINKER:--stack,33554432")
endif()

install(TARGETS morph
	RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

target_link_libraries(morph-cli PRIVATE PkgConfig::NT_READLINE)
