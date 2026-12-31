cmake_minimum_required(VERSION 3.21)

project(Prisma
    VERSION 0.2.0
    DESCRIPTION "Prisma digital painting studio"
    LANGUAGES CXX C
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

enable_testing()

option(PRISMA_DESKTOP_APP "Build the native PrismaUI desktop application" ON)
option(PRISMA_ENABLE_WEBP "Build WebP image codec via libwebp (CPM)" ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

include(cmake/CPM.cmake)

if (PRISMA_ENABLE_WEBP)
    CPMAddPackage(
        NAME libwebp
        GITHUB_REPOSITORY webmproject/libwebp
        GIT_TAG v1.5.0
        GIT_SHALLOW TRUE
        OPTIONS
            "WEBP_BUILD_ANIM_UTILS OFF"
            "WEBP_BUILD_CWEBP OFF"
            "WEBP_BUILD_DWEBP OFF"
            "WEBP_BUILD_GIF2WEBP OFF"
            "WEBP_BUILD_IMG2WEBP OFF"
            "WEBP_BUILD_VWEBP OFF"
            "WEBP_BUILD_WEBPINFO OFF"
            "WEBP_BUILD_LIBWEBPMUX ON"
            "WEBP_BUILD_WEBPMUX OFF"
            "WEBP_BUILD_EXTRAS OFF"
            "WEBP_LINK_STATIC ON"
            "BUILD_SHARED_LIBS OFF"
    )
endif()

if (PRISMA_DESKTOP_APP)
    CPMAddPackage(
        NAME PrismaUI
        GITHUB_REPOSITORY IllusionDX/PrismaUI
        GIT_TAG main
        GIT_SHALLOW TRUE
    )
endif()

add_subdirectory(src)
