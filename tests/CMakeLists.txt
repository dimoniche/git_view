find_package(Qt6 REQUIRED COMPONENTS Test)

function(git_view_add_test name)
    add_executable(${name} ${name}.cpp ${ARGN})

    set_target_properties(${name} PROPERTIES AUTOMOC ON)

    target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(${name} PRIVATE Qt6::Test git_view_core)
    if(GIT_VIEW_WARNING_FLAGS)
        target_compile_options(${name} PRIVATE ${GIT_VIEW_WARNING_FLAGS})
    endif()

    add_test(NAME ${name} COMMAND ${name})
endfunction()

git_view_add_test(test_log_parser)
git_view_add_test(test_graph_layout)
git_view_add_test(test_status_parser)
git_view_add_test(test_diff_parser)
git_view_add_test(test_git_staged_diff)
git_view_add_test(test_git_process_runner)
git_view_add_test(test_credentials)
git_view_add_test(test_log_filter)
git_view_add_test(test_stash)
git_view_add_test(test_language ${CMAKE_SOURCE_DIR}/src/ui/Language.cpp)

git_view_add_test(test_working_file_editor
    ${CMAKE_SOURCE_DIR}/src/ui/WorkingFileEditorDialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/SourceCodeView.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/SourceChangeHighlighter.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/CodeSyntax.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/EditorTheme.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/DialogTitleBar.cpp
)
target_link_libraries(test_working_file_editor PRIVATE Qt6::Widgets)
set_tests_properties(test_working_file_editor PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Manual-only: needs a real repository, e.g.
#   GIT_VIEW_LIVE_REPO=$PWD ./build/tests/test_live_staged
add_executable(test_live_staged test_live_staged.cpp)
set_target_properties(test_live_staged PROPERTIES AUTOMOC ON)
target_include_directories(test_live_staged PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_live_staged PRIVATE Qt6::Test git_view_core)

if(UNIX)
    git_view_add_test(test_pty_session ${CMAKE_SOURCE_DIR}/src/ui/PtySession.cpp)
endif()

add_test(NAME test_translations_complete
    COMMAND ${CMAKE_COMMAND}
        -DTS_FILE=${CMAKE_SOURCE_DIR}/translations/git_view_ru.ts
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_translations.cmake)

if(GIT_VIEW_LUPDATE_BIN)
    add_test(NAME test_translations_up_to_date
        COMMAND ${CMAKE_COMMAND}
            -DLUPDATE=${GIT_VIEW_LUPDATE_BIN}
            -DSRC_DIR=${CMAKE_SOURCE_DIR}/src
            -DTS_FILE=${CMAKE_SOURCE_DIR}/translations/git_view_ru.ts
            -P ${CMAKE_CURRENT_SOURCE_DIR}/check_translations_up_to_date.cmake)
endif()
