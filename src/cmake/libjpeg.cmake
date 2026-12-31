# libjpeg-turbo in our build.
#
# Its CMakeLists refuses add_subdirectory() on purpose and asks to be brought in with
# ExternalProject_Add instead, so that is what this does: it configures and builds in a tree
# of its own when the build reaches it, and the target below is what our code links.
include(ExternalProject)

set(PRISMA_JPEG_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libjpeg-turbo")
set(PRISMA_JPEG_BUILD "${CMAKE_BINARY_DIR}/libjpeg-turbo")

file(MAKE_DIRECTORY "${PRISMA_JPEG_BUILD}")

if(MSVC)
    set(PRISMA_JPEG_LIB_NAME "jpeg-static.lib")
else()
    set(PRISMA_JPEG_LIB_NAME "libjpeg.a")
endif()

if(CMAKE_CONFIGURATION_TYPES)
    set(PRISMA_JPEG_BYPRODUCT "${PRISMA_JPEG_BUILD}/$<CONFIG>/${PRISMA_JPEG_LIB_NAME}")
else()
    set(PRISMA_JPEG_BYPRODUCT "${PRISMA_JPEG_BUILD}/${PRISMA_JPEG_LIB_NAME}")
endif()

ExternalProject_Add(prisma_libjpeg
    SOURCE_DIR "${PRISMA_JPEG_SOURCE}"
    BINARY_DIR "${PRISMA_JPEG_BUILD}"
    CMAKE_ARGS
        -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
        -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
        -DENABLE_SHARED=OFF
        -DENABLE_STATIC=ON
        -DWITH_TURBOJPEG=OFF
        -DWITH_TOOLS=OFF
        -DWITH_TESTS=OFF
        -DWITH_FUZZ=OFF
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG> --target jpeg-static
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS "${PRISMA_JPEG_BYPRODUCT}"
)

add_library(prisma_jpeg STATIC IMPORTED GLOBAL)
if(CMAKE_CONFIGURATION_TYPES)
    set_target_properties(prisma_jpeg PROPERTIES
        IMPORTED_CONFIGURATIONS "Debug;Release;RelWithDebInfo;MinSizeRel"
        IMPORTED_LOCATION_DEBUG "${PRISMA_JPEG_BUILD}/Debug/${PRISMA_JPEG_LIB_NAME}"
        IMPORTED_LOCATION_RELEASE "${PRISMA_JPEG_BUILD}/Release/${PRISMA_JPEG_LIB_NAME}"
        IMPORTED_LOCATION_RELWITHDEBINFO "${PRISMA_JPEG_BUILD}/RelWithDebInfo/${PRISMA_JPEG_LIB_NAME}"
        IMPORTED_LOCATION_MINSIZEREL "${PRISMA_JPEG_BUILD}/MinSizeRel/${PRISMA_JPEG_LIB_NAME}"
        INTERFACE_INCLUDE_DIRECTORIES "${PRISMA_JPEG_SOURCE}/src;${PRISMA_JPEG_BUILD}"
    )
else()
    set_target_properties(prisma_jpeg PROPERTIES
        IMPORTED_LOCATION "${PRISMA_JPEG_BUILD}/${PRISMA_JPEG_LIB_NAME}"
        INTERFACE_INCLUDE_DIRECTORIES "${PRISMA_JPEG_SOURCE}/src;${PRISMA_JPEG_BUILD}"
    )
endif()
add_dependencies(prisma_jpeg prisma_libjpeg)
