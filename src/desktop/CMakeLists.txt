# Native C++20 Prisma Desktop Application built on PrismaUI + prisma_engine

set(PRISMA_DESKTOP_CORE_SOURCES
    dock/dock_layout.cpp
    studio_brushes.cpp
    studio_io.cpp
    studio_store.cpp
)

set(PRISMA_DESKTOP_UI_SOURCES
    d3d11_canvas_gpu.cpp
    dock/dock_workspace.cpp
    widgets/scrub_bar.cpp
    widgets/text_input_box.cpp
    widgets/color_wheel.cpp
    widgets/brush_size_grid.cpp
    widgets/antialias_strip.cpp
    widgets/stroke_preview.cpp
    widgets/navigator_preview.cpp
    widgets/layer_thumbnail.cpp
    widgets/gradient_bar.cpp
    widgets/pressure_curve.cpp
    panels/titlebar_panel.cpp
    panels/left_dock_panel.cpp
    panels/canvas_viewport.cpp
    panels/right_dock_panel.cpp
    dialogs/modal_host.cpp
    dialogs/document_dialogs.cpp
    dialogs/filter_dialogs.cpp
    dialogs/brush_detail_dialog.cpp
    dialogs/session_dialog.cpp
)

if (WIN32)
    add_executable(Prisma WIN32 main.cpp ${PRISMA_DESKTOP_CORE_SOURCES} ${PRISMA_DESKTOP_UI_SOURCES})
else()
    add_executable(Prisma main.cpp ${PRISMA_DESKTOP_CORE_SOURCES} ${PRISMA_DESKTOP_UI_SOURCES})
endif()

target_include_directories(Prisma PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
)

target_compile_definitions(Prisma PRIVATE
    PRISMA_APP_VERSION="${PROJECT_VERSION}"
    PRISMA_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_link_libraries(Prisma PRIVATE
    prismaui
    prisma_engine
    prisma_net
    prisma_json
)

if (MSVC)
    target_compile_options(Prisma PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(Prisma PRIVATE -Wall -Wextra)
endif()

# Copy SVG icons next to the executable so standalone runs always find assets/icons
add_custom_command(TARGET Prisma POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets/icons"
        "$<TARGET_FILE_DIR:Prisma>/assets/icons"
    COMMENT "Copying Prisma SVG icons next to executable"
)

# Headless desktop studio regression tests (Catch2 v3 via CPM.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/Catch2.cmake)

add_executable(desktop_test
    tests/desktop_test.cpp
    ${PRISMA_DESKTOP_CORE_SOURCES}
    ${PRISMA_DESKTOP_UI_SOURCES}
)

target_include_directories(desktop_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
)

target_compile_definitions(desktop_test PRIVATE
    PRISMA_APP_VERSION="${PROJECT_VERSION}"
    PRISMA_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_link_libraries(desktop_test PRIVATE
    prismaui
    prisma_engine
    prisma_net
    prisma_json
    Catch2::Catch2WithMain
)

if (MSVC)
    target_compile_options(desktop_test PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(desktop_test PRIVATE -Wall -Wextra)
endif()

include(Catch)
catch_discover_tests(desktop_test)
