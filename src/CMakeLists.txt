include(GNUInstallDirs)

# Domain and git layers shared by the application and the unit tests.
set(GIT_VIEW_CORE_SOURCES
    core/Commit.cpp
    core/Branch.cpp
    core/Repo.cpp
    core/GraphLayout.cpp
    core/CommitDetails.cpp
    core/WorkingTreeChange.cpp
    git/PathUtils.cpp
    git/GitProcessRunner.cpp
    git/LogParser.cpp
    git/DiffParser.cpp
    git/StatusParser.cpp
    git/GitService.cpp
)

add_library(git_view_core STATIC ${GIT_VIEW_CORE_SOURCES})

target_include_directories(git_view_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${GIT_VIEW_GENERATED_DIR}
)

target_link_libraries(git_view_core PUBLIC Qt6::Core)

if(GIT_VIEW_WARNING_FLAGS)
    target_compile_options(git_view_core PRIVATE ${GIT_VIEW_WARNING_FLAGS})
endif()

set(GIT_VIEW_SOURCES
    main.cpp
    AppLaunchOptions.cpp
    ui/MainWindow.cpp
    ui/CommitGraphWidget.cpp
    ui/CommitHistoryView.cpp
    ui/CommitDetailsPanel.cpp
    ui/CommitDetailsDialog.cpp
    ui/WorkingChangesPanel.cpp
    ui/WorkingFileEditorDialog.cpp
    ui/RemotesDialog.cpp
    ui/StashDialog.cpp
    ui/RepoTerminalPanel.cpp
    ui/PtySession.cpp
    ui/VtermTerminalWidget.cpp
    ui/CodeSyntax.cpp
    ui/EditorTheme.cpp
    ui/Language.cpp
    ui/DiffHighlighter.cpp
    ui/DialogTitleBar.cpp
    ui/DiffViewerDialog.cpp
    ui/FileHistoryDialog.cpp
    ui/DiffViewerWidget.cpp
    ui/SourceChangeHighlighter.cpp
    ui/SourceCodeView.cpp
)

set(GIT_VIEW_RESOURCES ${CMAKE_SOURCE_DIR}/resources/git_view.qrc)

add_executable(git_view ${GIT_VIEW_SOURCES} ${GIT_VIEW_RESOURCES})

target_link_libraries(git_view PRIVATE git_view_core Qt6::Widgets Qt6::Concurrent)

if(GIT_VIEW_WARNING_FLAGS)
    target_compile_options(git_view PRIVATE ${GIT_VIEW_WARNING_FLAGS})
endif()

# Translations are optional: without a working Qt 6 lrelease the app builds
# in English only. /usr/bin/lrelease is often a qtchooser shim pointing at a
# missing Qt 5 install, so every candidate is validated by running it.
set(GIT_VIEW_TS_FILES ${CMAKE_SOURCE_DIR}/translations/git_view_ru.ts)
set(GIT_VIEW_LRELEASE_BIN "" CACHE FILEPATH "Qt 6 lrelease executable")

function(git_view_find_lrelease out_var)
    set(_candidates)
    if(GIT_VIEW_LRELEASE_BIN)
        list(APPEND _candidates "${GIT_VIEW_LRELEASE_BIN}")
    endif()
    list(APPEND _candidates "${QT_HOST_PATH}/bin/lrelease" "${QT_HOST_PATH}/bin/lrelease6")
    foreach(_prefix IN LISTS CMAKE_PREFIX_PATH)
        list(APPEND _candidates "${_prefix}/bin/lrelease" "${_prefix}/bin/lrelease6")
    endforeach()
    list(APPEND _candidates /usr/lib/qt6/bin/lrelease /usr/lib/qt6/bin/lrelease6)

    find_program(_qmake6 NAMES qmake6 qmake-qt6)
    if(_qmake6)
        execute_process(COMMAND ${_qmake6} -query QT_HOST_BINS
            OUTPUT_VARIABLE _qt_host_bins OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        if(_qt_host_bins)
            list(APPEND _candidates "${_qt_host_bins}/lrelease")
        endif()
    endif()

    find_program(_lrelease_in_path NAMES lrelease6 lrelease)
    if(_lrelease_in_path)
        list(APPEND _candidates "${_lrelease_in_path}")
    endif()

    foreach(_candidate IN LISTS _candidates)
        if(NOT EXISTS "${_candidate}")
            continue()
        endif()
        execute_process(COMMAND "${_candidate}" -version
            RESULT_VARIABLE _rc OUTPUT_QUIET ERROR_QUIET)
        if(_rc EQUAL 0)
            set(${out_var} "${_candidate}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${out_var} "" PARENT_SCOPE)
endfunction()

set(GIT_VIEW_QM_FILES "")
git_view_find_lrelease(_lrelease)
if(_lrelease AND EXISTS ${GIT_VIEW_TS_FILES})
    set(GIT_VIEW_QM_DIR ${CMAKE_CURRENT_BINARY_DIR}/i18n)
    file(MAKE_DIRECTORY ${GIT_VIEW_QM_DIR})

    foreach(_ts ${GIT_VIEW_TS_FILES})
        get_filename_component(_name ${_ts} NAME_WE)
        set(_qm ${GIT_VIEW_QM_DIR}/${_name}.qm)
        add_custom_command(
            OUTPUT ${_qm}
            COMMAND ${_lrelease} ${_ts} -qm ${_qm}
            DEPENDS ${_ts}
            COMMENT "Compiling ${_name}.qm"
            VERBATIM)
        list(APPEND GIT_VIEW_QM_FILES ${_qm})
    endforeach()

    set_source_files_properties(${GIT_VIEW_QM_FILES} PROPERTIES GENERATED TRUE)
    qt_add_resources(git_view "translations"
        PREFIX "/i18n"
        BASE ${GIT_VIEW_QM_DIR}
        FILES ${GIT_VIEW_QM_FILES})
    add_custom_target(git_view_translations DEPENDS ${GIT_VIEW_QM_FILES})
    add_dependencies(git_view git_view_translations)
    target_compile_definitions(git_view PRIVATE GIT_VIEW_HAS_TRANSLATIONS=1)
    message(STATUS "Translations enabled (${_lrelease})")
else()
    message(STATUS "lrelease not found: building without translations")
endif()

# `cmake --build build --target git_view_lupdate` refreshes the .ts from sources.
set(_lupdate_candidates /usr/lib/qt6/bin/lupdate
    "${QT_HOST_PATH}/bin/lupdate" "${CMAKE_SOURCE_DIR}/../qt6/bin/lupdate")
find_program(_qmake6_for_lupdate NAMES qmake6 qmake-qt6)
if(_qmake6_for_lupdate)
    execute_process(COMMAND ${_qmake6_for_lupdate} -query QT_HOST_BINS
        OUTPUT_VARIABLE _qt_bins_for_lupdate OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
    if(_qt_bins_for_lupdate)
        list(APPEND _lupdate_candidates "${_qt_bins_for_lupdate}/lupdate")
    endif()
endif()
set(_lupdate "")
foreach(_candidate IN LISTS _lupdate_candidates)
    if(EXISTS "${_candidate}")
        execute_process(COMMAND "${_candidate}" -version
            RESULT_VARIABLE _rc OUTPUT_QUIET ERROR_QUIET)
        if(_rc EQUAL 0)
            set(_lupdate "${_candidate}")
            break()
        endif()
    endif()
endforeach()
if(_lupdate)
    set(GIT_VIEW_LUPDATE_BIN "${_lupdate}" CACHE INTERNAL "Qt 6 lupdate" FORCE)
    add_custom_target(git_view_lupdate
        COMMAND ${_lupdate} -no-obsolete ${CMAKE_SOURCE_DIR}/src -ts ${GIT_VIEW_TS_FILES}
        COMMENT "Updating translations"
        VERBATIM)
endif()

if(UNIX)
    target_link_libraries(git_view PRIVATE libvterm)
    target_compile_definitions(git_view PRIVATE GIT_VIEW_PTY_TERMINAL=1)
endif()

if(APPLE)
    set_target_properties(git_view PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.gitview.app"
        MACOSX_BUNDLE_BUNDLE_NAME "git_view"
        MACOSX_BUNDLE_DISPLAY_NAME "git_view"
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
        MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
        MACOSX_BUNDLE_COPYRIGHT "Copyright © git_view contributors"
    )
    set(_git_view_icon_png ${CMAKE_SOURCE_DIR}/resources/icons/git_view.png)
    target_sources(git_view PRIVATE ${_git_view_icon_png})
    set_source_files_properties(${_git_view_icon_png} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    install(TARGETS git_view BUNDLE DESTINATION .)
else()
    install(TARGETS git_view RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES ${CMAKE_SOURCE_DIR}/resources/icons/git_view.svg
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
            RENAME git_view.svg)
    foreach(_icon_size 48 128 256 512)
        install(FILES ${CMAKE_SOURCE_DIR}/resources/icons/git_view_${_icon_size}.png
                DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_icon_size}x${_icon_size}/apps
                RENAME git_view.png)
    endforeach()
endif()
