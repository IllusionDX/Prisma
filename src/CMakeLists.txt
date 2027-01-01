# xsimd, header only, vendored beside the other third-party code: the pixel work that is
# arithmetic and not a plain copy goes through it. Nothing needs a compiler flag of its own -
# the widest instruction set the compiler was told to target is the one it uses.
add_library(prisma_simd INTERFACE)
target_include_directories(prisma_simd INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/../vendor/xsimd/include)
target_compile_definitions(prisma_simd INTERFACE PRISMA_HAVE_XSIMD)

# ---- JPEG XL ----
#
# Vendored the way the reference vendors it: libjxl as a submodule, with its own
# submodules for highway, brotli and skcms. Everything that exists for its command line
# tools, its documentation and its viewers is dead weight in an application that decodes
# single images, and a static build is what keeps the result one directory to ship.
#
# Off when the submodule is not there, so a checkout without it still builds and says so.
option(PRISMA_JXL "Build with JPEG XL support (needs vendor/libjxl)" ON)

set(PRISMA_WITH_JXL OFF)
set(PRISMA_JXL_SOURCES "")
if(PRISMA_JXL AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libjxl/CMakeLists.txt")
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries" FORCE)
    set(JPEGXL_ENABLE_TOOLS OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_DEVTOOLS OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_DOXYGEN OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_MANPAGES OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_BENCHMARK OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_JNI OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_SJPEG OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_OPENEXR OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_VIEWERS OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_PLUGINS OFF CACHE BOOL "" FORCE)
    set(JPEGXL_ENABLE_TRANSCODE_JPEG OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libjxl
                     ${CMAKE_BINARY_DIR}/libjxl EXCLUDE_FROM_ALL)

    set(PRISMA_WITH_JXL ON)
    set(PRISMA_JXL_SOURCES paint/jxlcodec.h paint/jxlcodec.cpp)
    message(STATUS "JPEG XL: built from vendor/libjxl")
else()
    message(STATUS "JPEG XL: off (vendor/libjxl is not there)")
endif()

# ---- Format support: PNG, and the zlib under it ----
#
# Qt writes a correct PNG but sets no compression level of its own and cannot interlace
# one; libpng is the reference implementation. Off when the submodules are not there.
option(PRISMA_PNG "Build with our own PNG support (needs vendor/libpng, vendor/zlib)" ON)

set(PRISMA_WITH_PNG OFF)
set(PRISMA_PNG_SOURCES "")
if(PRISMA_PNG AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libpng/CMakeLists.txt"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/zlib/CMakeLists.txt")
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries" FORCE)

    # zlib first, offered to libpng as the target its find_package looks for.
    set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    # Left on so that zlibstatic belongs to an export set: libpng installs its own targets
    # and CMake refuses a dependency that is in none. Nothing here is installed.
    set(ZLIB_INSTALL ON CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../vendor/zlib
                     ${CMAKE_BINARY_DIR}/zlib EXCLUDE_FROM_ALL)
    add_library(ZLIB::ZLIB ALIAS zlibstatic)
    set(ZLIB_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/zlib" CACHE PATH "" FORCE)
    set(ZLIB_LIBRARY zlibstatic CACHE STRING "" FORCE)

    set(PNG_SHARED OFF CACHE BOOL "" FORCE)
    set(PNG_STATIC ON CACHE BOOL "" FORCE)
    set(PNG_TESTS OFF CACHE BOOL "" FORCE)
    set(PNG_TOOLS OFF CACHE BOOL "" FORCE)
    set(PNG_EXECUTABLES OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libpng
                     ${CMAKE_BINARY_DIR}/libpng EXCLUDE_FROM_ALL)

    set(PRISMA_WITH_PNG ON)
    set(PRISMA_PNG_SOURCES paint/pngcodec.h paint/pngcodec.cpp)
    message(STATUS "PNG: built from vendor/libpng and vendor/zlib")
else()
    message(STATUS "PNG: off (vendor/libpng and vendor/zlib are not both there)")
endif()

# ---- Format support: JPEG ----
#
# Qt writes a JPEG but sets no subsampling, and its CMYK ones are converted to RGB on the
# way in and cannot be written at all. libjpeg-turbo does both. Off when the submodule is
# not there.
option(PRISMA_JPEG "Build with our own JPEG support (needs vendor/libjpeg-turbo)" ON)

set(PRISMA_WITH_JPEG OFF)
set(PRISMA_JPEG_SOURCES "")
if(PRISMA_JPEG AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libjpeg-turbo/CMakeLists.txt")
    # Its own CMakeLists refuses add_subdirectory on purpose, so it is an external project:
    # see cmake/libjpeg.cmake, which is where the target it makes is set up.
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/libjpeg.cmake)

    set(PRISMA_WITH_JPEG ON)
    set(PRISMA_JPEG_SOURCES paint/jpegcodec.h paint/jpegcodec.cpp)
    message(STATUS "JPEG: built from vendor/libjpeg-turbo")
else()
    message(STATUS "JPEG: off (vendor/libjpeg-turbo is not there)")
endif()

# ---- Format support: TIFF ----
#
# This Qt reads and writes no TIFF at all, so the reference implementation is vendored. Its
# tools, tests and optional codecs are off: LZW and PackBits are built in. Off when the
# submodule is not there.
option(PRISMA_TIFF "Build with TIFF support (needs vendor/libtiff)" ON)

set(PRISMA_WITH_TIFF OFF)
set(PRISMA_TIFF_SOURCES "")
if(PRISMA_TIFF AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libtiff/CMakeLists.txt")
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries" FORCE)
    set(tiff-static ON CACHE BOOL "Build a static TIFF library" FORCE)
    set(tiff-tools OFF CACHE BOOL "" FORCE)
    set(tiff-tests OFF CACHE BOOL "" FORCE)
    set(tiff-contrib OFF CACHE BOOL "" FORCE)
    set(tiff-docs OFF CACHE BOOL "" FORCE)
    set(tiff-cxx OFF CACHE BOOL "" FORCE)
    # The optional codecs: this reads and writes whole images, and LZW and PackBits are
    # built in, so none of these are worth a dependency.
    set(zlib OFF CACHE BOOL "" FORCE)
    set(libdeflate OFF CACHE BOOL "" FORCE)
    set(jpeg OFF CACHE BOOL "" FORCE)
    set(old-jpeg OFF CACHE BOOL "" FORCE)
    set(jbig OFF CACHE BOOL "" FORCE)
    set(lerc OFF CACHE BOOL "" FORCE)
    set(lzma OFF CACHE BOOL "" FORCE)
    set(zstd OFF CACHE BOOL "" FORCE)
    set(webp OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libtiff
                     ${CMAKE_BINARY_DIR}/libtiff EXCLUDE_FROM_ALL)

    set(PRISMA_WITH_TIFF ON)
    set(PRISMA_TIFF_SOURCES paint/tiffcodec.h paint/tiffcodec.cpp)
    message(STATUS "TIFF: built from vendor/libtiff")
else()
    message(STATUS "TIFF: off (vendor/libtiff is not there)")
endif()

# ---- Color management: lcms2 ----
#
# A color space is an ICC profile, and the reference implementation of ICC is lcms2: it is
# the only reasonable way to read the table profiles that printing uses, and it is where the
# intent and the black point compensation come from. Its two plugins are GPL and this is not,
# so they stay off. Off when the submodule is not there.
option(PRISMA_LCMS "Build with color management (needs vendor/lcms2)" ON)

set(PRISMA_WITH_LCMS OFF)
set(PRISMA_LCMS_SOURCES "")
if(PRISMA_LCMS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/lcms2/CMakeLists.txt")
    set(LCMS2_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(LCMS2_BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(LCMS2_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    set(LCMS2_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(LCMS2_WITH_FASTFLOAT OFF CACHE BOOL "" FORCE)
    set(LCMS2_WITH_THREADED_PLUGIN OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../vendor/lcms2
                     ${CMAKE_BINARY_DIR}/lcms2 EXCLUDE_FROM_ALL)

    set(PRISMA_WITH_LCMS ON)
    set(PRISMA_LCMS_SOURCES paint/colorspace.h paint/colorspace.cpp)
    message(STATUS "Color: built from vendor/lcms2")
else()
    message(STATUS "Color: off (vendor/lcms2 is not there)")
endif()

# ---- nlohmann/json (headers only) ----
#
# Vendored the way the reference vendors it, because a preset file is the one
# thing meant to be read by both programs. Header-only, so it is an include path
# and nothing else.
add_library(prisma_json INTERFACE)
target_include_directories(prisma_json INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/../vendor/json/single_include)

# ---- SQLite (the resource index) ----
#
# The amalgamation: one C file and one header, public domain. It is not a submodule like the
# others because sqlite.org publishes the amalgamation rather than a CMake build of its own.
# The files are the truth and this is the index over them, so nothing here is a copy of
# anything that only lives here.
add_library(prisma_sqlite STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../vendor/sqlite/sqlite3.c)
target_include_directories(prisma_sqlite PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../vendor/sqlite)
# No dynamic loading, no double-quoted string literals taken for identifiers, and one
# connection used from one thread at a time. The database is three tables this program made.
target_compile_definitions(prisma_sqlite PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_DQS=0
)

# ---- MyPaint (libmypaint, the second brush engine) ----
#
# libmypaint is the brush engine MyPaint and others paint with. Its own build is
# autotools, so its sources are listed here and built as one static library; the
# two brush-settings headers are generated from brushsettings.json by its own
# generate.py. It is built without GLib: mypaint-brush.c guards its glib.h include
# behind MYPAINT_CONFIG_USE_GLIB and mypaint-glib-compat.h supplies the few types
# the rest needs, so a plain config.h with the flag off is the whole of it.
#
# json-c is libmypaint's own JSON reader, what its brush loader parses a .myb
# with. It is C, so the C++ nlohmann in vendor/json cannot stand in for it.
#
# Off when the submodules or Python are not there, so such a checkout still builds.
option(PRISMA_MYPAINT "Build with the MyPaint brush engine (needs vendor/libmypaint, vendor/json-c)" ON)

set(PRISMA_WITH_MYPAINT OFF)
set(PRISMA_MYPAINT_SOURCES "")
if(PRISMA_MYPAINT
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libmypaint/mypaint-brush.c"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/json-c/CMakeLists.txt")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(NOT Python3_Interpreter_FOUND)
        message(STATUS "MyPaint: off (needs Python to generate its brush-settings headers)")
    else()
        # A static json-c, and none of its command line tools or tests.
        set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries" FORCE)
        set(BUILD_STATIC_LIBS OFF CACHE BOOL "" FORCE)
        set(BUILD_APPS OFF CACHE BOOL "" FORCE)
        set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
        set(DISABLE_WERROR ON CACHE BOOL "" FORCE)
        add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../vendor/json-c
                         ${CMAKE_BINARY_DIR}/json-c EXCLUDE_FROM_ALL)

        set(LIBMYPAINT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libmypaint")
        set(LIBMYPAINT_GEN "${CMAKE_BINARY_DIR}/libmypaint-gen")
        file(MAKE_DIRECTORY "${LIBMYPAINT_GEN}")

        # generate.py reads brushsettings.json beside itself and writes these two,
        # the same headers a libmypaint release tarball ships.
        execute_process(
            COMMAND ${Python3_EXECUTABLE} "${LIBMYPAINT_DIR}/generate.py"
                    "${LIBMYPAINT_GEN}/mypaint-brush-settings-gen.h"
                    "${LIBMYPAINT_GEN}/brushsettings-gen.h"
            RESULT_VARIABLE LM_GEN_RESULT
            ERROR_VARIABLE LM_GEN_ERROR
            OUTPUT_QUIET)
        if(NOT LM_GEN_RESULT EQUAL 0)
            message(FATAL_ERROR "MyPaint: generate.py failed: ${LM_GEN_ERROR}")
        endif()
        # The config.h a configure would have written, with GLib turned off. Nothing
        # else is defined, because the code tests the rest with #ifdef.
        file(WRITE "${LIBMYPAINT_GEN}/config.h"
            "#ifndef MYPAINT_CONFIG_H\n#define MYPAINT_CONFIG_H\n#define MYPAINT_CONFIG_USE_GLIB 0\n#endif\n")

        add_library(prisma_mypaint STATIC
            "${LIBMYPAINT_DIR}/brushmodes.c"
            "${LIBMYPAINT_DIR}/fifo.c"
            "${LIBMYPAINT_DIR}/helpers.c"
            "${LIBMYPAINT_DIR}/mypaint-mapping.c"
            "${LIBMYPAINT_DIR}/mypaint.c"
            "${LIBMYPAINT_DIR}/mypaint-brush.c"
            "${LIBMYPAINT_DIR}/mypaint-brush-settings.c"
            "${LIBMYPAINT_DIR}/mypaint-fixed-tiled-surface.c"
            "${LIBMYPAINT_DIR}/mypaint-matrix.c"
            "${LIBMYPAINT_DIR}/mypaint-symmetry.c"
            "${LIBMYPAINT_DIR}/mypaint-rectangle.c"
            "${LIBMYPAINT_DIR}/mypaint-surface.c"
            "${LIBMYPAINT_DIR}/mypaint-tiled-surface.c"
            "${LIBMYPAINT_DIR}/operationqueue.c"
            "${LIBMYPAINT_DIR}/rng-double.c"
            "${LIBMYPAINT_DIR}/tilemap.c")
        # Public, because the engine that drives libmypaint lives in the paint
        # core and includes these headers too.
        target_include_directories(prisma_mypaint PUBLIC
            "${LIBMYPAINT_DIR}"
            "${LIBMYPAINT_GEN}")
        target_link_libraries(prisma_mypaint PUBLIC json-c)

        set(PRISMA_WITH_MYPAINT ON)
        set(PRISMA_MYPAINT_SOURCES paint/mypaintengine.h paint/mypaintengine.cpp)
        message(STATUS "MyPaint: built from vendor/libmypaint and vendor/json-c")
    endif()
else()
    message(STATUS "MyPaint: off (vendor/libmypaint or vendor/json-c is not there)")
endif()

# ---- Brush packs (miniz, the zip under a pack) ----
#
# A brush pack is a zip, the shape MyPaint and Drawpile exchange brushes in, so the
# program needs to read and write one. miniz is the smallest way to: one C file, MIT,
# and it both inflates and deflates without pulling zlib out of the PNG path it is
# already in.
#
# Off when the submodule is not there, so such a checkout still builds.
option(PRISMA_PACKS "Build brush packs, a zip (needs vendor/miniz)" ON)

set(PRISMA_WITH_PACKS OFF)
set(PRISMA_PACKS_SOURCES "")
if(PRISMA_PACKS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/miniz/CMakeLists.txt")
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../vendor/miniz
                     ${CMAKE_BINARY_DIR}/miniz EXCLUDE_FROM_ALL)

    set(PRISMA_WITH_PACKS ON)
    message(STATUS "Packs: built from vendor/miniz")
else()
    message(STATUS "Packs: off (vendor/miniz is not there)")
endif()

# ---- The paint engine (no toolkit) ----
#
# The document model, the layers and tiles, the brushes, undo, the image codecs and the brush
# parsers, in one static library that links no UI framework. Every front end links this same
# library - the PrismaUI desktop application, the C ABI library, and the headless tests.
add_library(prisma_engine STATIC
    paint/intrect.h
    paint/blend.h
    paint/tilegrid.h
    paint/pixelformat.h
    paint/half.h
    paint/pixelbuffer.h
    paint/pixelops.h
    paint/tiletexture.h
    paint/spline.h
    paint/dab.h
    paint/tipmask.h
    paint/diagtrace.h
    paint/stroke.h
    paint/strokeworker.h
    paint/strokeworker.cpp
    paint/stroketarget.h
    paint/strokerecording.h
    paint/texturemask.h
    paint/layer.h
    paint/parser/gimp/tipfile.h
    paint/parser/gimp/tipfile.cpp
    paint/parser/abr/abrfile.h
    paint/parser/abr/abrfile.cpp
    paint/parser/abr/abrdescriptor.h
    paint/parser/abr/abrdescriptor.cpp
    paint/parser/sut/sutfile.h
    paint/parser/sut/sutfile.cpp
    paint/brush.h
    paint/brush.cpp
    paint/brushengine.h
    paint/brushengine.cpp
    paint/raster/rasterbackend.h
    paint/raster/tilebinning.h
    paint/raster/rasterbackend.cpp
    paint/raster/scalarbackend.cpp
    paint/raster/sse2backend.cpp
    paint/raster/avx2backend.cpp
    paint/raster/vulkandevice.h
    paint/raster/vulkandevice.cpp
    paint/raster/vulkanstrokepool.h
    paint/raster/vulkancomputebackend.cpp
    paint/raster/d3d11computebackend.cpp
    paint/raster/vulkancompositor.h
    paint/raster/vulkancompositor.cpp
    paint/viewport/canvasviewport.h
    paint/viewport/canvasviewport.cpp
    paint/viewport/vulkanviewport.cpp
    paint/viewport/d3d11viewport.cpp
    paint/viewport/opengl3viewport.cpp
    paint/dynamics.h
    paint/dynamics.cpp
    paint/strokemask.h
    paint/strokemask.cpp
    paint/penfilter.h
    paint/painter.h
    paint/painter.cpp
    paint/mixspace.h
    paint/mixspace.cpp
    paint/fill.h
    paint/fill.cpp
    paint/liquify.cpp
    paint/transform.cpp
    paint/magicfill.cpp
    paint/selection_ops.cpp
    paint/canvas_ops.cpp
    paint/gradient.cpp
    paint/filters.cpp
    paint/psdreader.h
    paint/psdreader.cpp
    paint/psdwriter.h
    paint/psdwriter.cpp
    ${PRISMA_LCMS_SOURCES}
    ${PRISMA_JXL_SOURCES}
    ${PRISMA_TIFF_SOURCES}
    ${PRISMA_JPEG_SOURCES}
    ${PRISMA_PNG_SOURCES}
    paint/quantize.h
    paint/quantize.cpp
    paint/rgba8image.h
    paint/bmpcodec.h
    paint/bmpcodec.cpp
    paint/gifcodec.h
    paint/gifcodec.cpp
    paint/icocodec.h
    paint/icocodec.cpp
    paint/pnmcodec.h
    paint/pnmcodec.cpp
    paint/xbmcodec.h
    paint/xbmcodec.cpp
    paint/xpmcodec.h
    paint/xpmcodec.cpp
    ${PRISMA_MYPAINT_SOURCES}
    paint/metadata.h
    paint/metadata.cpp
    paint/curve.h
    paint/curve.cpp
    paint/document.h
    paint/document.cpp
    paint/documentfile.h
    paint/documentfile.cpp
    paint/undo.h
    paint/undo.cpp
    paint/clip/clipcontainer.h
    paint/clip/clipcontainer.cpp
    paint/clip/clipdatabase.h
    paint/clip/clipdatabase.cpp
    paint/clip/clipreader.h
    paint/clip/clipreader.cpp
    paint/clip/clipraster.h
    paint/clip/clipraster.cpp
    paint/brushstyle.h
    paint/brushstyle.cpp
    paint/brushplot.h
    paint/brushplot.cpp
)
target_include_directories(prisma_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# No code generator touches this target: it has no Q_OBJECT, and leaving the Qt tools out of
# it is what lets the library build on a machine without Qt.
set_target_properties(prisma_engine PROPERTIES AUTOMOC OFF AUTORCC OFF AUTOUIC OFF)
# json is for the manifest of the document's own file (.prisma): text that a person can read
# and a tool can parse, with the tiles travelling beside it as bytes.
target_link_libraries(prisma_engine PUBLIC prisma_simd prisma_sqlite prisma_json)

if(MSVC)
    # Compile only the runtime-dispatched AVX2 kernel TU with /arch:AVX2 so the
    # rest of prisma_engine remains portable across non-AVX2 CPUs.
    set_source_files_properties(paint/raster/avx2backend.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64|i[3-6]86")
    set_source_files_properties(paint/raster/avx2backend.cpp PROPERTIES COMPILE_OPTIONS "-mavx2")
endif()

# ---- Vulkan 1.1 Compute Shader backend (GLSL 460 -> SPIR-V 1.3, dynamically loaded) ----
option(PRISMA_VULKAN_COMPUTE "Build cross-platform Vulkan 1.1 Compute Shader brush backend" ON)
if(PRISMA_VULKAN_COMPUTE)
    find_path(PRISMA_VULKAN_INCLUDE_DIR vulkan/vulkan.h
        HINTS "$ENV{VULKAN_SDK}/Include" "$ENV{VULKAN_SDK}/include"
              /usr/include /usr/local/include)
    find_program(PRISMA_GLSLANG_VALIDATOR glslangValidator
        HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")

    if(PRISMA_VULKAN_INCLUDE_DIR AND PRISMA_GLSLANG_VALIDATOR)
        set(PRISMA_SHADER_GEN_DIR "${CMAKE_BINARY_DIR}/generated-shaders")
        file(MAKE_DIRECTORY "${PRISMA_SHADER_GEN_DIR}")
        set(PRISMA_ROUND_DAB_COMP "${CMAKE_CURRENT_SOURCE_DIR}/paint/raster/shaders/round_dab.comp")
        set(PRISMA_ROUND_DAB_SPV_H "${PRISMA_SHADER_GEN_DIR}/round_dab_spv.h")
        set(PRISMA_COMPOSITE_TILES_COMP "${CMAKE_CURRENT_SOURCE_DIR}/paint/raster/shaders/composite_tiles.comp")
        set(PRISMA_COMPOSITE_TILES_SPV_H "${PRISMA_SHADER_GEN_DIR}/composite_tiles_spv.h")
        set(PRISMA_COMMIT_STROKE_COMP "${CMAKE_CURRENT_SOURCE_DIR}/paint/raster/shaders/commit_stroke.comp")
        set(PRISMA_COMMIT_STROKE_SPV_H "${PRISMA_SHADER_GEN_DIR}/commit_stroke_spv.h")
        set(PRISMA_VIEWPORT_QUAD_VERT "${CMAKE_CURRENT_SOURCE_DIR}/paint/viewport/shaders/viewport_quad.vert")
        set(PRISMA_VIEWPORT_QUAD_VERT_SPV_H "${PRISMA_SHADER_GEN_DIR}/viewport_quad_vert_spv.h")
        set(PRISMA_VIEWPORT_QUAD_FRAG "${CMAKE_CURRENT_SOURCE_DIR}/paint/viewport/shaders/viewport_quad.frag")
        set(PRISMA_VIEWPORT_QUAD_FRAG_SPV_H "${PRISMA_SHADER_GEN_DIR}/viewport_quad_frag_spv.h")

        add_custom_command(
            OUTPUT "${PRISMA_ROUND_DAB_SPV_H}"
            COMMAND "${PRISMA_GLSLANG_VALIDATOR}" -V --target-env vulkan1.1 --vn kRoundDabSpv
                    -o "${PRISMA_ROUND_DAB_SPV_H}" "${PRISMA_ROUND_DAB_COMP}"
            DEPENDS "${PRISMA_ROUND_DAB_COMP}"
            COMMENT "Compiling GLSL 460 compute shader -> SPIR-V 1.3 (Vulkan 1.1): round_dab.comp"
            VERBATIM)
        add_custom_command(
            OUTPUT "${PRISMA_COMPOSITE_TILES_SPV_H}"
            COMMAND "${PRISMA_GLSLANG_VALIDATOR}" -V --target-env vulkan1.1 --vn kCompositeTilesSpv
                    -o "${PRISMA_COMPOSITE_TILES_SPV_H}" "${PRISMA_COMPOSITE_TILES_COMP}"
            DEPENDS "${PRISMA_COMPOSITE_TILES_COMP}"
            COMMENT "Compiling GLSL 460 compute shader -> SPIR-V 1.3 (Vulkan 1.1): composite_tiles.comp"
            VERBATIM)
        add_custom_command(
            OUTPUT "${PRISMA_COMMIT_STROKE_SPV_H}"
            COMMAND "${PRISMA_GLSLANG_VALIDATOR}" -V --target-env vulkan1.1 --vn kCommitStrokeSpv
                    -o "${PRISMA_COMMIT_STROKE_SPV_H}" "${PRISMA_COMMIT_STROKE_COMP}"
            DEPENDS "${PRISMA_COMMIT_STROKE_COMP}"
            COMMENT "Compiling GLSL 460 compute shader -> SPIR-V 1.3 (Vulkan 1.1): commit_stroke.comp"
            VERBATIM)
        add_custom_command(
            OUTPUT "${PRISMA_VIEWPORT_QUAD_VERT_SPV_H}"
            COMMAND "${PRISMA_GLSLANG_VALIDATOR}" -V --target-env vulkan1.1 --vn kViewportQuadVertSpv
                    -o "${PRISMA_VIEWPORT_QUAD_VERT_SPV_H}" "${PRISMA_VIEWPORT_QUAD_VERT}"
            DEPENDS "${PRISMA_VIEWPORT_QUAD_VERT}"
            COMMENT "Compiling GLSL 460 vertex shader -> SPIR-V 1.3 (Vulkan 1.1): viewport_quad.vert"
            VERBATIM)
        add_custom_command(
            OUTPUT "${PRISMA_VIEWPORT_QUAD_FRAG_SPV_H}"
            COMMAND "${PRISMA_GLSLANG_VALIDATOR}" -V --target-env vulkan1.1 --vn kViewportQuadFragSpv
                    -o "${PRISMA_VIEWPORT_QUAD_FRAG_SPV_H}" "${PRISMA_VIEWPORT_QUAD_FRAG}"
            DEPENDS "${PRISMA_VIEWPORT_QUAD_FRAG}"
            COMMENT "Compiling GLSL 460 fragment shader -> SPIR-V 1.3 (Vulkan 1.1): viewport_quad.frag"
            VERBATIM)
        add_custom_target(prisma_spirv_shaders
            DEPENDS "${PRISMA_ROUND_DAB_SPV_H}" "${PRISMA_COMPOSITE_TILES_SPV_H}" "${PRISMA_COMMIT_STROKE_SPV_H}"
                    "${PRISMA_VIEWPORT_QUAD_VERT_SPV_H}" "${PRISMA_VIEWPORT_QUAD_FRAG_SPV_H}")
        add_dependencies(prisma_engine prisma_spirv_shaders)

        target_compile_definitions(prisma_engine PRIVATE PRISMA_HAVE_VULKAN_COMPUTE)
        target_include_directories(prisma_engine PRIVATE
            "${PRISMA_VULKAN_INCLUDE_DIR}"
            "${PRISMA_SHADER_GEN_DIR}")
        message(STATUS "Vulkan 1.1 Compute: enabled (headers=${PRISMA_VULKAN_INCLUDE_DIR}, glslang=${PRISMA_GLSLANG_VALIDATOR})")
    else()
        message(STATUS "Vulkan 1.1 Compute: off (requires Vulkan headers + glslangValidator; AVX2/Scalar active)")
    endif()
endif()

if(WIN32)
    # The glyph path calls GDI (GetGlyphOutlineW on the face's memory DC).
    target_link_libraries(prisma_engine PUBLIC gdi32)
elseif(UNIX AND NOT APPLE)
    target_link_libraries(prisma_engine PUBLIC ${CMAKE_DL_LIBS})
endif()

if(PRISMA_WITH_JXL)
    target_compile_definitions(prisma_engine PUBLIC PRISMA_HAVE_JXL)
    target_link_libraries(prisma_engine PUBLIC jxl jxl_threads jxl_cms)
endif()
if(PRISMA_WITH_TIFF)
    target_compile_definitions(prisma_engine PUBLIC PRISMA_HAVE_TIFF)
    target_link_libraries(prisma_engine PUBLIC tiff)
endif()
if(PRISMA_WITH_PNG)
    target_compile_definitions(prisma_engine PUBLIC PRISMA_HAVE_PNG PRISMA_HAVE_ZLIB)
    target_link_libraries(prisma_engine PUBLIC png_static ZLIB::ZLIB)
endif()
if(PRISMA_WITH_JPEG)
    target_compile_definitions(prisma_engine PUBLIC PRISMA_HAVE_JPEG)
    target_link_libraries(prisma_engine PUBLIC prisma_jpeg)
endif()
if(TARGET webp)
    target_sources(prisma_engine PRIVATE
        paint/webpcodec.h
        paint/webpcodec.cpp
    )
    target_compile_definitions(prisma_engine PUBLIC PRISMA_HAVE_WEBP)
    target_link_libraries(prisma_engine PUBLIC webp)
    if(TARGET libwebpmux)
        target_compile_definitions(prisma_engine PRIVATE PRISMA_HAVE_WEBPMUX)
        target_link_libraries(prisma_engine PRIVATE libwebpmux)
    endif()
    if(TARGET webpdemux)
        target_compile_definitions(prisma_engine PRIVATE PRISMA_HAVE_WEBPDEMUX)
        target_link_libraries(prisma_engine PRIVATE webpdemux)
    endif()
    message(STATUS "WebP: built from CPM libwebp")
endif()
if(PRISMA_WITH_LCMS)
    target_compile_definitions(prisma_engine PUBLIC PRISMA_HAVE_LCMS)
    target_link_libraries(prisma_engine PUBLIC lcms2)
endif()
if(PRISMA_WITH_MYPAINT)
    target_link_libraries(prisma_engine PUBLIC prisma_mypaint)
endif()

# ---- Native C ABI shared library (for Avalonia / .NET and other front ends) ----
option(PRISMA_NATIVE "Build the prisma_native C ABI shared library" ON)
if(PRISMA_NATIVE)
    add_library(prisma_native SHARED
        native/include/prisma/prisma_engine.h
        native/src/prisma_internal.h
        native/src/prisma_doc.cpp
        native/src/prisma_layers.cpp
        native/src/prisma_paint.cpp
        native/src/prisma_render.cpp
        native/src/prisma_viewport.cpp
        native/src/prisma_io.cpp
        native/src/prisma_imageio.cpp
        native/src/prisma_clip.cpp
        native/src/prisma_nativefile.cpp
        native/src/prisma_sut.cpp
    )
    target_include_directories(prisma_native
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/native/include
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/native/src
    )
    target_compile_definitions(prisma_native PRIVATE PRISMA_NATIVE_EXPORTS)
    target_link_libraries(prisma_native PRIVATE prisma_engine)
    set_target_properties(prisma_native PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/native"
    )
endif()

# ---- Headless core engine tests ----
add_executable(paint_test
    tools/paint_test.cpp
)
target_include_directories(paint_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(paint_test PRIVATE prisma_engine)

add_executable(clip_test
    tools/clip_test.cpp
)
target_include_directories(clip_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(clip_test PRIVATE PRISMA_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
target_link_libraries(clip_test PRIVATE prisma_engine)

add_executable(image_test
    tools/image_test.cpp
)
target_include_directories(image_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(image_test PRIVATE prisma_engine)

add_executable(sut_test
    tools/sut_test.cpp
)
target_include_directories(sut_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sut_test PRIVATE prisma_engine)

add_test(NAME paint_test COMMAND paint_test)
add_test(NAME clip_test COMMAND clip_test)
add_test(NAME image_test COMMAND image_test)
add_test(NAME sut_test COMMAND sut_test)

# ---- Authoritative Multiplayer / Network Session Engine (prisma_net) ----
add_library(prisma_net STATIC
    net/network_protocol.h
    net/network_protocol.cpp
    net/transport.h
    net/websocket_transport.cpp
    net/tunnel_provider.h
    net/tunnel_provider.cpp
    net/session_manager.h
    net/session_manager.cpp
)
target_include_directories(prisma_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(prisma_net PUBLIC prisma_engine)
if (WIN32)
    target_link_libraries(prisma_net PUBLIC ws2_32 winhttp)
endif()
if (MSVC)
    target_compile_options(prisma_net PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(prisma_net PRIVATE -Wall -Wextra)
endif()

# ---- Native PrismaUI Desktop Application ----
if (PRISMA_DESKTOP_APP AND TARGET prismaui)
    add_subdirectory(desktop)
endif()
