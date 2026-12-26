cmake_minimum_required(VERSION 3.20)
# macOS: the oldest macOS the bundle loads on (decision 13); without it, the build Mac's own
# version (minos 26 on macOS 26). 15.0 = what LTX Alpha Gen's Mac bundles carry. Before project().
set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "Oldest macOS the bundle loads on")
project(MatteRefineOFX LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 14)  # OFX 1.4 Support uses throw() specs and auto_ptr
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Release version (0.1.0 = Fill Holes; 0.1.1 = Solid Core, View Matte default, Solid Above
# 0.95, decimals, Save Matte, diagnostics; 0.1.2 = soft Solid Core (Feather px), macOS; 0.2.0 = Clean & Crush, Contour Smooth, Shrink/Grow, Edge Width, Snap to Image, Foreground Colour, QC views, matte on source alpha; 0.3.0 = Analyze Frame, Ignore Outer px, colour management, speed; 0.4.0 = filter layout: picture mandatory, matte on the source alpha, no Matte clip; 0.5.0 = Limit input, Match Picture, shared parameter table + chain, matterefine-run CLI). Also the OFX plugin version (major.minor) and the
# release package name.
set(MR_VERSION "0.5.0")
string(REPLACE "." ";" MR_VERSION_PARTS "${MR_VERSION}")
list(GET MR_VERSION_PARTS 0 MR_VERSION_MAJOR)
list(GET MR_VERSION_PARTS 1 MR_VERSION_MINOR)
# Build identity for the version label and the log. -DMR_GIT=<hash> overrides it
# (scripts/build_remote.sh builds from a copy without .git).
if(NOT MR_GIT)
  execute_process(COMMAND git -C ${CMAKE_SOURCE_DIR} rev-parse --short HEAD
    OUTPUT_VARIABLE MR_GIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
if(NOT MR_GIT)
  set(MR_GIT "nogit")
endif()
# Matte Refine ML tools (ofx/ml, decision 27): off by default, a plain build needs no ML runtime.
option(MR_BUILD_ML "Build the Matte Refine ML tools" OFF)
# Merge Probe (ofx/merge/probe): logging-only input-layout probe for Matte Merge (decision 37).
# Matte Merge (ofx/merge, decision 37): off by default, as MR_BUILD_ML.
option(MR_BUILD_MERGE "Build the Matte Merge core and its tests" OFF)
option(MR_BUILD_MERGE_PROBE "Build the Matte Merge input probe plugin" OFF)
# Edge Recipes Flame probe (docs/edge_recipes.md 4.9): off by default.
option(MR_BUILD_RECIPES_PROBE "Build the Edge Recipes multi-effect probe plugin" OFF)
# Edge Recipes (decision 41, docs/edge_recipes.md): needs the ML and Merge cores. Off by default.
option(MR_BUILD_RECIPES "Build the Edge Recipes bundle and its cores" OFF)
# Plate Tools (decision 43, docs/plate_merge.md): two-plate operations (first: Plate Merge). Needs the
# Merge core (distance transform, systest host). Off by default.
option(MR_BUILD_PLATE "Build the Plate Tools bundle (Plate Merge) and its core" OFF)
# matterefine-run (ofx/cli, docs/cli.md): Matte Refine's command line; needs OpenImageIO 2.5
# (-DCMAKE_PREFIX_PATH=<conda env>). Off by default.
option(MR_BUILD_CLI "Build the matterefine-run command line" OFF)
set(OFX_DIR ${CMAKE_SOURCE_DIR}/third_party/openfx)
set(BUNDLE_NAME MatteRefine)
set(BUNDLE_DIR ${CMAKE_BINARY_DIR}/${BUNDLE_NAME}.ofx.bundle)
find_package(Threads REQUIRED)

# OpenFX 1.4 Support library (vendored, BSD). It still uses std::auto_ptr.
add_library(ofx_support STATIC
  ${OFX_DIR}/Support/Library/ofxsCore.cpp
  ${OFX_DIR}/Support/Library/ofxsImageEffect.cpp
  ${OFX_DIR}/Support/Library/ofxsInteract.cpp
  ${OFX_DIR}/Support/Library/ofxsLog.cpp
  ${OFX_DIR}/Support/Library/ofxsMultiThread.cpp
  ${OFX_DIR}/Support/Library/ofxsParams.cpp
  ${OFX_DIR}/Support/Library/ofxsProperty.cpp
  ${OFX_DIR}/Support/Library/ofxsPropertyValidation.cpp)
target_include_directories(ofx_support PUBLIC ${OFX_DIR}/include ${OFX_DIR}/Support/include)
target_compile_options(ofx_support PRIVATE -w -fvisibility=hidden)

# OS-specific sources behind ofx/src/platform.h and the bundle's binary folder (OFX:
# Linux-x86-64; MacOS, as the installed Mac plugins and LTX Alpha Gen use). macOS: decision 13.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(MR_PLATFORM_SOURCES ofx/src/platform_linux.cpp)
  set(MR_ARCH_DIR Linux-x86-64)
elseif(APPLE)
  set(MR_PLATFORM_SOURCES ofx/src/platform_macos.cpp)
  set(MR_ARCH_DIR MacOS)
else()
  message(FATAL_ERROR "No platform layer for ${CMAKE_SYSTEM_NAME} yet (ofx/src/platform.h)")
endif()

# The operations: pure logic, shared with the unit tests (decision 3).
add_library(mr_ops STATIC ofx/src/ops/morphology.cpp ofx/src/ops/edge_field.cpp
  ofx/src/ops/fill_holes.cpp ofx/src/ops/solid_core.cpp ofx/src/ops/snap_to_image.cpp
  ofx/src/ops/foreground_colour.cpp ofx/src/ops/clean_background.cpp
  ofx/src/ops/contour_smooth.cpp ofx/src/ops/analyze_frame.cpp ofx/src/ops/shrink_grow.cpp ofx/src/ops/edge_width.cpp
  ofx/src/ops/region_trimap.cpp ofx/src/ops/region_limit.cpp ofx/src/ops/picture_softness.cpp
  ofx/src/ops/refine_params.cpp ofx/src/ops/refine_chain.cpp)
target_include_directories(mr_ops PUBLIC ofx/src)
target_compile_options(mr_ops PRIVATE -Wall -Wextra -fvisibility=hidden)
target_link_libraries(mr_ops PUBLIC Threads::Threads)

add_library(${BUNDLE_NAME} MODULE
  ofx/src/plugin.cpp
  ofx/src/log.cpp
  ofx/src/user_config.cpp
  ofx/src/process.cpp
  ofx/src/env_info.cpp
  ofx/src/ocio_encoding.cpp
  ${MR_PLATFORM_SOURCES})
target_link_libraries(${BUNDLE_NAME} PRIVATE ofx_support mr_ops)
# ofxsSupportPrivate.h: retrieveImageEffectPointer for the colour entry point (decision 23).
target_include_directories(${BUNDLE_NAME} PRIVATE ${OFX_DIR}/Support/Library)
target_compile_definitions(${BUNDLE_NAME} PRIVATE MR_VERSION="${MR_VERSION}" MR_GIT="${MR_GIT}"
  MR_VERSION_MAJOR=${MR_VERSION_MAJOR} MR_VERSION_MINOR=${MR_VERSION_MINOR})
target_compile_options(${BUNDLE_NAME} PRIVATE -Wall -Wextra -Wno-deprecated-declarations -Wno-deprecated
  -fvisibility=hidden)
# Export only the two OFX entry points. libstdc++ is linked dynamically: Flame uses the system
# /lib64/libstdc++.so.6 (GCC 11), so building with Rocky 9's GCC 11 matches the host exactly.
# macOS: the vendored osxSymbols list; ld's default for undefined symbols is already "error".
if(APPLE)
  target_link_options(${BUNDLE_NAME} PRIVATE
    -Wl,-exported_symbols_list,${OFX_DIR}/Support/include/osxSymbols)
  # Minimal bundle description, as most installed Mac OFX bundles carry one.
  file(WRITE ${BUNDLE_DIR}/Contents/Info.plist
"<?xml version=\"1.0\" encoding=\"UTF-8\"?>
<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">
<plist version=\"1.0\">
<dict>
  <key>CFBundleExecutable</key><string>${BUNDLE_NAME}.ofx</string>
  <key>CFBundleIdentifier</key><string>com.janklier.matterefine</string>
  <key>CFBundleName</key><string>Matte Refine</string>
  <key>CFBundlePackageType</key><string>BNDL</string>
  <key>CFBundleVersion</key><string>${MR_VERSION}</string>
  <key>CFBundleShortVersionString</key><string>${MR_VERSION}</string>
</dict>
</plist>
")
else()
  target_link_options(${BUNDLE_NAME} PRIVATE
    -Wl,--version-script=${OFX_DIR}/Support/include/linuxSymbols -Wl,--no-undefined)
endif()
set_target_properties(${BUNDLE_NAME} PROPERTIES
  PREFIX "" SUFFIX ".ofx"
  LIBRARY_OUTPUT_DIRECTORY ${BUNDLE_DIR}/Contents/${MR_ARCH_DIR})

# Synthetic test mattes (CLAUDE.md "Synthetic mattes"): the unit tests use them in memory,
# mr_synth writes them as EXR for evaluation and demos in Flame.
add_library(mr_synth_lib STATIC ofx/tools/synth.cpp)
target_include_directories(mr_synth_lib PUBLIC ofx/tools)
add_executable(mr_synth ofx/tools/mr_synth.cpp)
target_link_libraries(mr_synth PRIVATE mr_synth_lib)
# Match Picture Softness (F4), measurement only: picture + matte (.npy) -> per-segment widths (docs/defocus_match.md).
add_executable(mr_softness ofx/tools/mr_softness.cpp)
target_link_libraries(mr_softness PRIVATE mr_ops mr_synth_lib)
# USERGUIDE.md's pictures (docs/images/README.txt): not in the default build; needs zlib. With
# MR_BUILD_ML also the ML images (the ML cores and ONNX Runtime; the targets come from ofx/ml).
find_package(ZLIB)
if(ZLIB_FOUND)
  add_executable(mr_guide_images EXCLUDE_FROM_ALL ofx/tools/mr_guide_images.cpp)
  target_link_libraries(mr_guide_images PRIVATE mr_ops mr_synth_lib ZLIB::ZLIB)
  if(MR_BUILD_ML)
    target_compile_definitions(mr_guide_images PRIVATE MR_GUIDE_ML=1)
    target_link_libraries(mr_guide_images PRIVATE mr_ml_ort mr_ml_chain mr_ml_smart_fill mr_ml_temporal)
  endif()
endif()

enable_testing()
add_executable(test_fill_holes ofx/tests/test_fill_holes.cpp)
target_link_libraries(test_fill_holes PRIVATE mr_ops mr_synth_lib)
add_test(NAME fill_holes COMMAND test_fill_holes)
add_executable(test_solid_core ofx/tests/test_solid_core.cpp)
target_link_libraries(test_solid_core PRIVATE mr_ops mr_synth_lib)
add_test(NAME solid_core COMMAND test_solid_core)
add_executable(test_edge_field ofx/tests/test_edge_field.cpp)
target_link_libraries(test_edge_field PRIVATE mr_ops mr_synth_lib)
add_test(NAME edge_field COMMAND test_edge_field)
add_executable(test_ocio_encoding ofx/tests/test_ocio_encoding.cpp ofx/src/ocio_encoding.cpp)
target_include_directories(test_ocio_encoding PRIVATE ofx/src)
add_test(NAME ocio_encoding COMMAND test_ocio_encoding)
add_executable(test_synth ofx/tests/test_synth.cpp)
target_link_libraries(test_synth PRIVATE mr_synth_lib)
add_test(NAME synth COMMAND test_synth ${CMAKE_BINARY_DIR})
add_executable(test_snap_to_image ofx/tests/test_snap_to_image.cpp)
target_link_libraries(test_snap_to_image PRIVATE mr_ops mr_synth_lib)
add_test(NAME snap_to_image COMMAND test_snap_to_image)
add_executable(test_foreground_colour ofx/tests/test_foreground_colour.cpp)
target_link_libraries(test_foreground_colour PRIVATE mr_ops mr_synth_lib)
add_test(NAME foreground_colour COMMAND test_foreground_colour)
add_executable(test_clean_background ofx/tests/test_clean_background.cpp)
target_link_libraries(test_clean_background PRIVATE mr_ops mr_synth_lib)
add_test(NAME clean_background COMMAND test_clean_background)
add_executable(test_contour_smooth ofx/tests/test_contour_smooth.cpp)
target_link_libraries(test_contour_smooth PRIVATE mr_ops mr_synth_lib)
add_test(NAME contour_smooth COMMAND test_contour_smooth)
add_executable(test_analyze_frame ofx/tests/test_analyze_frame.cpp)
target_link_libraries(test_analyze_frame PRIVATE mr_ops mr_synth_lib)
add_test(NAME analyze_frame COMMAND test_analyze_frame)
add_executable(test_shrink_grow ofx/tests/test_shrink_grow.cpp)
target_link_libraries(test_shrink_grow PRIVATE mr_ops mr_synth_lib)
add_test(NAME shrink_grow COMMAND test_shrink_grow)
add_executable(test_edge_width ofx/tests/test_edge_width.cpp)
target_link_libraries(test_edge_width PRIVATE mr_ops mr_synth_lib)
add_test(NAME edge_width COMMAND test_edge_width)
add_executable(test_region_trimap ofx/tests/test_region_trimap.cpp)
target_link_libraries(test_region_trimap PRIVATE mr_ops)
add_test(NAME region_trimap COMMAND test_region_trimap)
set_tests_properties(region_trimap PROPERTIES LABELS smoke)
add_executable(test_region_limit ofx/tests/test_region_limit.cpp)
target_link_libraries(test_region_limit PRIVATE mr_ops mr_synth_lib)
add_test(NAME region_limit COMMAND test_region_limit)
set_tests_properties(region_limit PROPERTIES LABELS smoke)
add_executable(test_picture_softness ofx/tests/test_picture_softness.cpp)
target_link_libraries(test_picture_softness PRIVATE mr_ops mr_synth_lib)
add_test(NAME picture_softness COMMAND test_picture_softness)
set_tests_properties(picture_softness PROPERTIES LABELS smoke)
add_executable(test_refine_chain ofx/tests/test_refine_chain.cpp)
target_link_libraries(test_refine_chain PRIVATE mr_ops mr_synth_lib)
add_test(NAME refine_chain COMMAND test_refine_chain)
set_tests_properties(refine_chain PROPERTIES LABELS smoke)

add_executable(test_load_bundle ofx/tests/test_load_bundle.cpp)
target_include_directories(test_load_bundle PRIVATE ${OFX_DIR}/include)
target_link_libraries(test_load_bundle PRIVATE dl)
add_dependencies(test_load_bundle ${BUNDLE_NAME})
add_test(NAME load_bundle
  COMMAND test_load_bundle ${BUNDLE_DIR}/Contents/${MR_ARCH_DIR}/${BUNDLE_NAME}.ofx)
# System test: MatteRefine.ofx in the Flame-like host of Matte Merge (ofx/merge/systest/ofx_host.*,
# from LTX Alpha Gen): the filter layout (decision 4), render = the ops run directly, the footers.
add_executable(refine_systest ofx/tests/refine_systest.cpp ofx/merge/systest/ofx_host.cpp)
target_include_directories(refine_systest PRIVATE ofx/merge/systest ${OFX_DIR}/include)
target_link_libraries(refine_systest PRIVATE mr_ops mr_synth_lib ${CMAKE_DL_LIBS} Threads::Threads)
add_dependencies(refine_systest ${BUNDLE_NAME})
add_test(NAME refine_systest COMMAND refine_systest ${BUNDLE_DIR}/Contents/${MR_ARCH_DIR}/${BUNDLE_NAME}.ofx
  ${CMAKE_BINARY_DIR}/systest_home)

if(MR_BUILD_ML)
  add_subdirectory(ofx/ml)
endif()
if(MR_BUILD_MERGE)
  add_subdirectory(ofx/merge)
  if(TARGET mr_guide_images)  # the Matte Merge images (ofx/merge/tools/mm_guide_images.inc)
    target_compile_definitions(mr_guide_images PRIVATE MR_GUIDE_MERGE=1)
    target_include_directories(mr_guide_images PRIVATE ofx/merge/tools)
    target_link_libraries(mr_guide_images PRIVATE mr_merge_core mr_merge_synth)
  endif()
endif()
if(MR_BUILD_MERGE_PROBE)
  add_subdirectory(ofx/merge/probe)
endif()
if(MR_BUILD_RECIPES_PROBE)
  add_subdirectory(ofx/recipes/probe)
endif()
if(MR_BUILD_PLATE)
  if(NOT MR_BUILD_MERGE)
    message(FATAL_ERROR "MR_BUILD_PLATE needs MR_BUILD_MERGE=ON")
  endif()
  add_subdirectory(ofx/plate)
endif()
if(MR_BUILD_RECIPES)
  if(NOT MR_BUILD_ML OR NOT MR_BUILD_MERGE)
    message(FATAL_ERROR "MR_BUILD_RECIPES needs MR_BUILD_ML=ON and MR_BUILD_MERGE=ON")
  endif()
  add_subdirectory(ofx/recipes)
endif()
if(MR_BUILD_CLI)
  add_subdirectory(ofx/cli)
endif()
