# morph-fastcgi — FastCGI front-end for the Morph agent
#
# Builds a single executable `morph-fastcgi` that links against the static
# libraries already produced by the parent project (nbase::nbase morph-cjson, morph-db,
# morph-session, morph-agent, etc).  Optional; gated on BUILD_FASTCGI.

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(FCGI_UV REQUIRED IMPORTED_TARGET libuv>=1.44)
set(_FCGI_FOUND FALSE)

pkg_check_modules(FCGI QUIET fcgi)
if(FCGI_FOUND)
    set(_FCGI_FOUND TRUE)
endif()

# Fallback: probe the legacy header location directly.
if(NOT _FCGI_FOUND)
    find_path(FCGI_INCLUDE_DIR fcgiapp.h)
    find_library(FCGI_LIBRARY NAMES fcgi)
    if(FCGI_INCLUDE_DIR AND FCGI_LIBRARY)
        set(FCGI_INCLUDE_DIRS "${FCGI_INCLUDE_DIR}")
        set(FCGI_LIBRARIES    "${FCGI_LIBRARY}")
        set(_FCGI_FOUND TRUE)
    endif()
endif()

if(NOT _FCGI_FOUND)
    message(FATAL_ERROR
        "BUILD_FASTCGI=ON requires libfcgi. "
        "Install fcgi2 (e.g. apt install libfcgi-dev) and re-configure.")
endif()

set(FCGI_SOURCES
    fcgi_io.c
    security.c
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
    auth.c
    router.c
    stream_pool.c
    stream_transport.c
    agent_bridge.c
    main.c
    handlers/health.c
    handlers/admin.c
    handlers/users.c
    handlers/sessions.c
    handlers/jobs.c
    handlers/agents.c
    handlers/feedback.c
    handlers/shares.c
    handlers/turns.c
    adapters/turn_events.c
    presentation/media_refs.c
    presentation/session_title.c
    presentation/response_feedback.c
    services/video_clip.c
    services/media_info.c
    services/thumbnail.c
    services/input_resources.c
    services/canvas_tools.c
    services/canvas_actions.c
    services/canvas_run_document.c
    services/canvas_execution.c
    services/canvas_execution_tools.c
    handlers/canvas.c
    handlers/canvas_workspace.c
    handlers/canvas_resources.c
    handlers/canvas_runs.c
    handlers/actions.c
    handlers/files.c
    handlers/file_operations.c
    services/file_journal.c
    services/file_worker.c
    handlers/file_upload_session.c
    handlers/file_mentions.c
    services/file_tools.c
    handlers/artifacts.c
    handlers/events.c)

add_executable(morph-fastcgi ${FCGI_SOURCES})
set_target_properties(morph-fastcgi PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
add_dependencies(morph-fastcgi morph-data morph-js-runner)

target_include_directories(morph-fastcgi PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${FCGI_INCLUDE_DIRS})

# The runtime facade exports its core static-library dependencies.
target_link_libraries(morph-fastcgi PRIVATE
    ${FCGI_LIBRARIES}
    PkgConfig::FCGI_UV
    morph-runtime
    blake3
    morph-canvas-layout
    morph-media
    nbase::nbase
    nothing_orm::sqlite
    Threads::Threads)

if(FCGI_LIBRARY_DIRS)
    target_link_directories(morph-fastcgi PRIVATE ${FCGI_LIBRARY_DIRS})
endif()
if(FCGI_CFLAGS_OTHER)
    target_compile_options(morph-fastcgi PRIVATE ${FCGI_CFLAGS_OTHER})
endif()

target_compile_options(morph-fastcgi PRIVATE -Wall -Wextra -Wno-unused-parameter)

install(TARGETS morph-fastcgi
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
