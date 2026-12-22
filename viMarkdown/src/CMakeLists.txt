cmake_minimum_required(VERSION 3.16)

set(TS_FILES viMarkdown_ja.ts)

set(PROJECT_SOURCES
    AutoTest.cpp
    GapBufferTest.cpp
    GapBufferTest.h
    LangDialog.cpp
    LangDialog.h
    LangDialog.ui
    LineBlock.h
    LineMgr.h
    LineMgrTest.cpp
    LineMgrTest.h
    MainWindow.cpp
    MainWindow.h
    MainWindow.ui
    MainWindow_search.cpp
    MarkdownPreview.cpp
    MarkdownPreview.h
    MarkdownPreviewInternal.h
    MarkdownPreviewParser.cpp
    MarkdownPreviewProto.cpp
    MarkdownPreviewProto.h
    MathRenderer.cpp
    MathRenderer.h
    MindMapView.cpp
    MindMapView.h
    RichTextEdit.cpp
    RichTextEdit.h
    SlideShow.cpp
    SlideShow.h
    TextDocument.cpp
    TextDocument.h
    TextDocumentTest.cpp
    TextDocumentTest.h
    TextEdit.cpp
    TextEdit.h
    UndoMgr.cpp
    UndoMgr.h
    UserAuthDialog.cpp
    UserAuthDialog.h
    UserAuthDialog.ui
    ViEngine.cpp
    ViEngine.h
    ViTest.cpp
    ViTest.h
    ViewLineBlock.h
    ViewLineMgr.h
    ViewLineMgrTest.cpp
    ViewLineMgrTest.h
    diff.cpp
    diff.h
    gap_buffer.h
    main.cpp
    ver.h
    ${TS_FILES}
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(viMarkdown
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
        MainWindow.qrc
    )
    qt_create_translation(QM_FILES ${CMAKE_SOURCE_DIR} ${TS_FILES})
else()
    add_executable(viMarkdown
        ${PROJECT_SOURCES}
        MainWindow.qrc
    )
    qt5_create_translation(QM_FILES ${CMAKE_SOURCE_DIR} ${TS_FILES})
endif()

target_include_directories(viMarkdown PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/3rdparty/lunasvg/include"
    "${CMAKE_SOURCE_DIR}/3rdparty/lunasvg/3rdparty/plutovg/include"
    "${CMAKE_SOURCE_DIR}/3rdparty/MicroTeX/src"
)

target_compile_definitions(viMarkdown PRIVATE
    LUNASVG_STATIC
    PLUTOVG_STATIC
    BUILD_QT
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    QT_NO_DEPRECATED_WARNINGS
)

if(MSVC)
    target_compile_options(viMarkdown PRIVATE /utf-8 /EHsc)
endif()

target_link_libraries(viMarkdown PRIVATE
    Qt${QT_VERSION_MAJOR}::Widgets
    Qt${QT_VERSION_MAJOR}::PrintSupport
    lunasvg
    LaTeX
)

add_custom_command(TARGET viMarkdown POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/3rdparty/MicroTeX/res"
        "$<TARGET_FILE_DIR:viMarkdown>/res"
    COMMENT "Copying MicroTeX resources to output directory"
)

if(${QT_VERSION} VERSION_LESS 6.1.0)
    set(BUNDLE_ID_OPTION MACOSX_BUNDLE_GUI_IDENTIFIER com.example.viMarkdown)
endif()
set_target_properties(viMarkdown PROPERTIES
    ${BUNDLE_ID_OPTION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

include(GNUInstallDirs)
install(TARGETS viMarkdown
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(viMarkdown)
endif()
