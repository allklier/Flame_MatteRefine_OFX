# Matte Refine ML (ofx/ml/CLAUDE.md): only with -DMR_BUILD_ML=ON. Phase 0: the benchmark tool.
# ONNX Runtime from a prebuilt package: -DORT_DIR=<dir with include/ and lib/> or the ORT_DIR
# environment variable. No network access during the build.
if(NOT ORT_DIR)
  set(ORT_DIR $ENV{ORT_DIR})
endif()
if(NOT ORT_DIR OR NOT EXISTS ${ORT_DIR}/include/onnxruntime_cxx_api.h)
  message(FATAL_ERROR "MR_BUILD_ML: set ORT_DIR to an extracted ONNX Runtime package (include/, lib/)")
endif()
find_library(ORT_LIB onnxruntime PATHS ${ORT_DIR}/lib NO_DEFAULT_PATH REQUIRED)

# Edge Refine (B1) without a model or OFX: trimap, tiles, blend back (C++14; tests use a fake model).
add_library(mr_ml_core STATIC src/edge_refine.cpp src/model_table.cpp src/gate.cpp)
target_include_directories(mr_ml_core PUBLIC src)
target_link_libraries(mr_ml_core PUBLIC mr_ops)
target_compile_options(mr_ml_core PRIVATE -Wall -Wextra -fvisibility=hidden)

add_executable(mr_ml_bench tools/mr_ml_bench.cpp)
target_include_directories(mr_ml_bench PRIVATE ${ORT_DIR}/include)
target_link_libraries(mr_ml_bench PRIVATE mr_ml_core mr_ops mr_synth_lib ${ORT_LIB})
target_compile_options(mr_ml_bench PRIVATE -Wall -Wextra)
# ORT 1.31 headers (C and C++ API) need C++17 (noexcept function typedefs, structured
# bindings); the plugin code stays C++14, so ORT must live in its own C++17 translation units.
set_target_properties(mr_ml_bench PROPERTIES CXX_STANDARD 17 BUILD_RPATH ${ORT_DIR}/lib)

# The log and the per-user config, shared with Matte Refine (one log file; ofx/src, unchanged).
add_library(mr_ml_support STATIC ${CMAKE_SOURCE_DIR}/ofx/src/log.cpp ${CMAKE_SOURCE_DIR}/ofx/src/user_config.cpp)
target_include_directories(mr_ml_support PUBLIC ${CMAKE_SOURCE_DIR}/ofx/src)
target_compile_options(mr_ml_support PRIVATE -fvisibility=hidden)

# ViTMatte through ONNX Runtime: the only C++17 code, behind a C++14 header (ort_runner.h).
add_library(mr_ml_ort STATIC src/ort_runner.cpp)
target_include_directories(mr_ml_ort PRIVATE ${ORT_DIR}/include)
target_link_libraries(mr_ml_ort PUBLIC mr_ml_core mr_ml_support ${ORT_LIB} ${CMAKE_DL_LIBS})
target_compile_options(mr_ml_ort PRIVATE -Wall -Wextra -fvisibility=hidden)
set_target_properties(mr_ml_ort PROPERTIES CXX_STANDARD 17)

set(MRML_VERSION "0.3.0")
string(REPLACE "." ";" MRML_VERSION_PARTS "${MRML_VERSION}")
list(GET MRML_VERSION_PARTS 0 MRML_VERSION_MAJOR)
list(GET MRML_VERSION_PARTS 1 MRML_VERSION_MINOR)
set(MRML_BUNDLE_DIR ${CMAKE_BINARY_DIR}/MatteRefineML.ofx.bundle)

# The runner protocol (decision 32). The client is C++14 and links nothing GPU: it goes into the
# plugin. Both sides compare MRML_BUILD_ID at the handshake (a different build is replaced).
set(MRML_BUILD_ID "${MRML_VERSION} ${MR_GIT}")
add_library(mr_ml_client STATIC src/runner_ipc.cpp src/runner_client.cpp)
target_include_directories(mr_ml_client PUBLIC src)
target_link_libraries(mr_ml_client PUBLIC mr_ml_core mr_ml_support)
target_compile_definitions(mr_ml_client PRIVATE MRML_BUILD_ID="${MRML_BUILD_ID}")
target_compile_options(mr_ml_client PRIVATE -Wall -Wextra -fvisibility=hidden)
# The server side without a model (C++14): the real runner and the fake test runner.
add_library(mr_ml_server STATIC src/runner_server.cpp)
target_link_libraries(mr_ml_server PUBLIC mr_ml_client Threads::Threads)
target_compile_options(mr_ml_server PRIVATE -Wall -Wextra -fvisibility=hidden)

# mr_ml_runner: owns ORT, CUDA and the models; one per user and machine, started by the plugin.
# Dev builds: inside the bundle, Contents/Resources/mr_ml_runner (where the plugin looks by
# default), libonnxruntime through the RUNPATH = the ORT_DIR lib folder (absolute), then
# $ORIGIN/lib. MRML_BUNDLE_ORT=ON (release builds, scripts/package_release.sh): the ORT libraries
# the runner needs are copied into Contents/Resources/lib and the RUNPATH is $ORIGIN/lib only, so
# the bundle works wherever it is installed. The CUDA libraries come from the config's
# ml_cuda_libs (runner_main.cpp; packaging/setup.sh installs them).
# mrml_runner(<target> <bundle dir> [<build id>]): the runner built into <bundle dir>/Contents/Resources/mr_ml_runner.
# A build id other than plugin 2's (MRML_BUILD_ID) gives another plugin its own runner (Edge Recipes,
# docs/edge_recipes.md 1.3; runner_main.cpp buildId()).
option(MRML_BUNDLE_ORT "Release layout: ONNX Runtime inside the ML bundle, runner RUNPATH $ORIGIN/lib only" OFF)
function(mrml_runner name bundle_dir)
  add_executable(${name} ${CMAKE_SOURCE_DIR}/ofx/ml/src/runner_main.cpp)
  target_include_directories(${name} PRIVATE ${ORT_DIR}/include)
  target_link_libraries(${name} PRIVATE mr_ml_server mr_ml_ort ${CMAKE_DL_LIBS})
  target_compile_options(${name} PRIVATE -Wall -Wextra)
  if(ARGC GREATER 2)
    target_compile_definitions(${name} PRIVATE MRML_RUNNER_BUILD_ID="${ARGV2}")
  endif()
  set_target_properties(${name} PROPERTIES CXX_STANDARD 17 OUTPUT_NAME mr_ml_runner
    RUNTIME_OUTPUT_DIRECTORY ${bundle_dir}/Contents/Resources
    BUILD_RPATH "${ORT_DIR}/lib;\$ORIGIN/lib" INSTALL_RPATH "\$ORIGIN/lib")
  if(MRML_BUNDLE_ORT)
    # The install RPATH at build time: without it CMake adds ORT_DIR/lib (a linked library's folder).
    set_target_properties(${name} PROPERTIES BUILD_WITH_INSTALL_RPATH ON)
    # libonnxruntime.so.1 (the runner's NEEDED) with its versioned file, the provider bridge and the
    # CUDA provider (ORT loads both from its own folder). Not the TensorRT provider.
    file(GLOB ort_libs ${ORT_DIR}/lib/libonnxruntime.so*)
    list(APPEND ort_libs ${ORT_DIR}/lib/libonnxruntime_providers_shared.so
      ${ORT_DIR}/lib/libonnxruntime_providers_cuda.so)
    add_custom_command(TARGET ${name} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory ${bundle_dir}/Contents/Resources/lib
      COMMAND cp -P ${ort_libs} ${bundle_dir}/Contents/Resources/lib/
      VERBATIM)
  endif()
endfunction()
mrml_runner(mr_ml_runner ${MRML_BUNDLE_DIR})

# The plugin (decision 27): bundle MatteRefineML.ofx.bundle, its own version. No ONNX Runtime and
# no CUDA in it (decision 32; test ml_bundle_deps): tiles go to mr_ml_runner.
add_library(MatteRefineML MODULE src/plugin_ml.cpp
  ${CMAKE_SOURCE_DIR}/ofx/src/process.cpp ${CMAKE_SOURCE_DIR}/ofx/src/env_info.cpp
  ${CMAKE_SOURCE_DIR}/ofx/src/ocio_encoding.cpp ${CMAKE_SOURCE_DIR}/${MR_PLATFORM_SOURCES})
target_link_libraries(MatteRefineML PRIVATE ofx_support mr_ml_chain mr_ml_smart_fill mr_ml_client mr_ml_core mr_ops
  mr_ml_support ${CMAKE_DL_LIBS})
add_dependencies(MatteRefineML mr_ml_runner)
target_include_directories(MatteRefineML PRIVATE ${OFX_DIR}/Support/Library)
# MR_VERSION: env_info's "plugin: Matte Refine <MR_VERSION>" line reads "Matte Refine ML <MRML_VERSION>".
target_compile_definitions(MatteRefineML PRIVATE MRML_VERSION="${MRML_VERSION}" MR_GIT="${MR_GIT}"
  MR_VERSION="ML ${MRML_VERSION}"
  MRML_VERSION_MAJOR=${MRML_VERSION_MAJOR} MRML_VERSION_MINOR=${MRML_VERSION_MINOR})
target_compile_options(MatteRefineML PRIVATE -Wall -Wextra -Wno-deprecated-declarations -Wno-deprecated
  -fvisibility=hidden)
if(APPLE)  # untested (decision 13): the layout only
  target_link_options(MatteRefineML PRIVATE -Wl,-exported_symbols_list,${OFX_DIR}/Support/include/osxSymbols)
else()
  target_link_options(MatteRefineML PRIVATE
    -Wl,--version-script=${OFX_DIR}/Support/include/linuxSymbols -Wl,--no-undefined)
endif()
set_target_properties(MatteRefineML PROPERTIES PREFIX "" SUFFIX ".ofx"
  LIBRARY_OUTPUT_DIRECTORY ${MRML_BUNDLE_DIR}/Contents/${MR_ARCH_DIR})

# Tests. The core with a fake model; the bundle loads without ORT or CUDA (decision 32) and links
# neither; a model smoke test through the in-process wrapper (skipped, exit 77, without
# MR_ML_MODELS; CUDA part skipped when no GPU is usable); the runner client against a fake runner;
# the real runner (skipped without the model).
add_executable(test_gate tests/test_gate.cpp)
target_link_libraries(test_gate PRIVATE mr_ml_core)
add_test(NAME ml_gate COMMAND test_gate)
add_executable(test_edge_refine tests/test_edge_refine.cpp)
target_link_libraries(test_edge_refine PRIVATE mr_ml_core mr_ops mr_synth_lib)
add_test(NAME ml_edge_refine COMMAND test_edge_refine)
add_executable(test_load_bundle_ml tests/test_load_bundle_ml.cpp)
target_include_directories(test_load_bundle_ml PRIVATE ${OFX_DIR}/include)
target_link_libraries(test_load_bundle_ml PRIVATE ${CMAKE_DL_LIBS})
add_dependencies(test_load_bundle_ml MatteRefineML)
add_test(NAME ml_load_bundle COMMAND test_load_bundle_ml
  ${MRML_BUNDLE_DIR}/Contents/${MR_ARCH_DIR}/MatteRefineML.ofx)
add_test(NAME ml_bundle_deps COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_bundle_deps.sh
  ${MRML_BUNDLE_DIR}/Contents/${MR_ARCH_DIR}/MatteRefineML.ofx)
add_executable(test_fake_runner tests/fake_runner.cpp)
target_link_libraries(test_fake_runner PRIVATE mr_ml_server)
add_executable(test_runner_client tests/test_runner_client.cpp)
target_link_libraries(test_runner_client PRIVATE mr_ml_server Threads::Threads)
add_dependencies(test_runner_client test_fake_runner)
add_test(NAME ml_runner_client COMMAND test_runner_client $<TARGET_FILE:test_fake_runner>)
set_tests_properties(ml_runner_client PROPERTIES TIMEOUT 300)
set(MR_ML_CUDA_LIBS "" CACHE PATH "Folder with the CUDA libraries for the ml_model smoke test")
add_executable(test_ml_model tests/test_ml_model.cpp)
target_link_libraries(test_ml_model PRIVATE mr_ml_ort mr_ml_core mr_ops mr_synth_lib)
set_target_properties(test_ml_model PROPERTIES BUILD_RPATH ${ORT_DIR}/lib)
add_test(NAME ml_model COMMAND test_ml_model "${MR_ML_MODELS}" "${MR_ML_CUDA_LIBS}")
set_tests_properties(ml_model PROPERTIES SKIP_RETURN_CODE 77)
add_executable(test_runner_real tests/test_runner_real.cpp)
target_link_libraries(test_runner_real PRIVATE mr_ml_client mr_ml_ort mr_ml_core mr_ops mr_synth_lib Threads::Threads)
set_target_properties(test_runner_real PROPERTIES BUILD_RPATH ${ORT_DIR}/lib)
add_dependencies(test_runner_real mr_ml_runner)
add_test(NAME ml_runner_real COMMAND test_runner_real $<TARGET_FILE:mr_ml_runner> "${MR_ML_MODELS}" "${MR_ML_CUDA_LIBS}")
set_tests_properties(ml_runner_real PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)

# The tiling covers every unknown pixel (no model needed); a smoke run when MR_ML_MODELS names a
# folder with vitmatte-small/model.onnx, else skipped (exit code 77).
add_test(NAME ml_tiling COMMAND mr_ml_bench --selfcheck)
set(MR_ML_MODELS "" CACHE PATH "Folder with the downloaded models (ofx/ml smoke test)")
add_test(NAME ml_smoke COMMAND sh -c
  "m='${MR_ML_MODELS}/vitmatte-small/model.onnx'; [ -f \"$m\" ] || { echo 'no model: skipped'; exit 77; }; exec \"$0\" --model \"$m\" --ep cpu --scene coarse --size 640x360 --tile 256 --repeat 1"
  $<TARGET_FILE:mr_ml_bench>)
set_tests_properties(ml_smoke PROPERTIES SKIP_RETURN_CODE 77)

# Smart Fill Holes (B3) core: holes classified by a segmentation (SegRunner) and / or the picture
# colour; BiRefNet pre / post. C++14, no OFX, no ORT. Tests with fake segmentations; the evaluation
# on the "gaps" scene (fakes + the real BiRefNet in-process; the real part skipped, exit 77, without
# MR_ML_MODELS/birefnet-lite/model.onnx).
add_library(mr_ml_smart_fill STATIC src/smart_fill.cpp)
target_include_directories(mr_ml_smart_fill PUBLIC src)
target_link_libraries(mr_ml_smart_fill PUBLIC mr_ml_core mr_ops)
target_compile_options(mr_ml_smart_fill PRIVATE -Wall -Wextra -fvisibility=hidden)
add_executable(test_smart_fill tests/test_smart_fill.cpp)
target_link_libraries(test_smart_fill PRIVATE mr_ml_smart_fill mr_ops mr_synth_lib)
add_test(NAME ml_smart_fill COMMAND test_smart_fill)
add_executable(eval_smart_fill tests/eval_smart_fill.cpp)
target_link_libraries(eval_smart_fill PRIVATE mr_ml_smart_fill mr_ml_ort mr_ops mr_synth_lib)
set_target_properties(eval_smart_fill PROPERTIES BUILD_RPATH ${ORT_DIR}/lib)
add_test(NAME ml_smart_fill_real COMMAND eval_smart_fill --quick --real-only "${MR_ML_MODELS}" "${MR_ML_CUDA_LIBS}")
set_tests_properties(ml_smart_fill_real PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)

# Temporal Stabilise (B4) without OFX: dense flow + the band / hole combine (C++14, no ORT).
add_library(mr_ml_temporal STATIC src/flow.cpp src/temporal.cpp)
target_include_directories(mr_ml_temporal PUBLIC src)
target_link_libraries(mr_ml_temporal PUBLIC mr_ops)
target_compile_options(mr_ml_temporal PRIVATE -Wall -Wextra -fvisibility=hidden)
add_executable(test_temporal tests/test_temporal.cpp)
target_link_libraries(test_temporal PRIVATE mr_ml_temporal mr_ops mr_synth_lib)
add_test(NAME ml_temporal COMMAND test_temporal)
# The evaluation on synth::makeSequence (not a test; ofx/ml/tests/temporal_eval.cpp for options).
add_executable(mr_temporal_eval tests/temporal_eval.cpp)
target_link_libraries(mr_temporal_eval PRIVATE mr_ml_temporal mr_ops mr_synth_lib)

# Jump Repair without OFX: short hallucinated jumps against the neighbour mattes (C++14, no ORT).
add_library(mr_ml_jump STATIC src/jump_repair.cpp)
target_include_directories(mr_ml_jump PUBLIC src)
target_link_libraries(mr_ml_jump PUBLIC mr_ops)
target_compile_options(mr_ml_jump PRIVATE -Wall -Wextra -fvisibility=hidden)
add_executable(test_jump_repair tests/test_jump_repair.cpp)
target_link_libraries(test_jump_repair PRIVATE mr_ml_jump mr_ops mr_synth_lib)
add_test(NAME ml_jump_repair COMMAND test_jump_repair)
# Numbers on a real matte sequence (a .npy of alpha; not a test: ofx/ml/tests/jump_eval.cpp).
add_executable(mr_jump_eval tests/jump_eval.cpp)
target_link_libraries(mr_jump_eval PRIVATE mr_ml_jump mr_ops)
# System test: MatteRefineML.ofx in the Flame-like host of Matte Merge (ofx/merge/systest/ofx_host.*):
# params, layout, Jump Repair rendered through the host (no model step).
add_executable(ml_systest tests/ml_systest.cpp ${CMAKE_SOURCE_DIR}/ofx/merge/systest/ofx_host.cpp)
target_include_directories(ml_systest PRIVATE ${CMAKE_SOURCE_DIR}/ofx/merge/systest ${OFX_DIR}/include)
target_link_libraries(ml_systest PRIVATE mr_ml_jump mr_ops mr_synth_lib ${CMAKE_DL_LIBS} Threads::Threads)
add_dependencies(ml_systest MatteRefineML)
add_test(NAME ml_systest COMMAND ml_systest ${MRML_BUNDLE_DIR}/Contents/${MR_ARCH_DIR}/MatteRefineML.ofx
  ${CMAKE_BINARY_DIR}/ml_systest_home)
set_tests_properties(ml_systest PROPERTIES TIMEOUT 300)

# Render chain (matte -> Jump Repair -> Temporal -> Smart Fill -> Edge Refine) without OFX; the plugin links it.
add_library(mr_ml_chain STATIC src/render_chain.cpp)
target_include_directories(mr_ml_chain PUBLIC src)
target_link_libraries(mr_ml_chain PUBLIC mr_ml_jump mr_ml_smart_fill mr_ml_temporal mr_ml_client mr_ml_core mr_ops)
target_compile_options(mr_ml_chain PRIVATE -Wall -Wextra -fvisibility=hidden)
add_executable(test_render_chain tests/test_render_chain.cpp)
target_link_libraries(test_render_chain PRIVATE mr_ml_chain mr_ml_server mr_synth_lib Threads::Threads)
add_dependencies(test_render_chain test_fake_runner)
add_test(NAME ml_render_chain COMMAND test_render_chain $<TARGET_FILE:test_fake_runner>)
set_tests_properties(ml_render_chain PROPERTIES TIMEOUT 300)

# Edge Refine's trimap rule against the synthetic truth with the real ViTMatte (B1 polish, hair
# trimap; not a test: ofx/ml/tests/trimap_eval.cpp for options).
add_executable(mr_trimap_eval tests/trimap_eval.cpp)
target_link_libraries(mr_trimap_eval PRIVATE mr_ml_ort mr_ml_core mr_ops mr_synth_lib)
set_target_properties(mr_trimap_eval PROPERTIES BUILD_RPATH ${ORT_DIR}/lib)
