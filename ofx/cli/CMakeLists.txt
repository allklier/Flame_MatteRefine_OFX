# matterefine-run (docs/cli.md): Matte Refine's chain on image sequences, shipped in the plugin bundle as
# Contents/Resources/bin/matterefine-run. OpenImageIO 2.5 (pinned: the library's name holds major.minor)
# comes from a conda environment: -DCMAKE_PREFIX_PATH=<env>.
find_package(OpenImageIO 2.5 REQUIRED)

# Everything but main(); image_io.cpp is the only file that uses OpenImageIO.
add_library(mr_cli STATIC image_io.cpp json.cpp sequence.cpp)
target_include_directories(mr_cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(mr_cli PRIVATE -Wall -Wextra)
target_link_libraries(mr_cli PUBLIC OpenImageIO::OpenImageIO)
if(NOT APPLE)
  # The environment's libraries may need a newer libstdc++ than the build machine's; at run time they get
  # the environment's own (found through the same run path).
  target_link_options(mr_cli INTERFACE -Wl,--allow-shlib-undefined)
endif()

# Run path: ../lib next to the binary's folder, nothing of the build machine. Installed as
# <env>/bin/matterefine-run that is the environment itself. In the build tree the bundle's Resources/lib is
# a link to the environment used here (scripts/package_release.sh takes it out of the package).
set(CLI_DIR ${BUNDLE_DIR}/Contents/Resources)
add_executable(matterefine_run matterefine_run.cpp)
target_link_libraries(matterefine_run PRIVATE mr_cli mr_ops)
target_compile_definitions(matterefine_run PRIVATE MR_VERSION="${MR_VERSION}" MR_GIT="${MR_GIT}")
target_compile_options(matterefine_run PRIVATE -Wall -Wextra)
if(APPLE)
  set(CLI_RPATH "@executable_path/../lib")
else()
  set(CLI_RPATH "$ORIGIN/../lib")
  # DT_RPATH, not DT_RUNPATH: a caller's LD_LIBRARY_PATH cannot put other libraries in front.
  target_link_options(matterefine_run PRIVATE -Wl,--disable-new-dtags)
endif()
set_target_properties(matterefine_run PROPERTIES OUTPUT_NAME matterefine-run
  RUNTIME_OUTPUT_DIRECTORY ${CLI_DIR}/bin BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "${CLI_RPATH}")
add_custom_command(TARGET matterefine_run POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E create_symlink $<TARGET_FILE_DIR:OpenImageIO::OpenImageIO> ${CLI_DIR}/lib)

# In ctest: files and the patterns, the tool against the plugin in the test host, the tool's contract.
add_executable(test_cli tests/test_cli.cpp ${CMAKE_SOURCE_DIR}/ofx/merge/systest/ofx_host.cpp)
target_include_directories(test_cli PRIVATE ${CMAKE_SOURCE_DIR}/ofx/merge/systest ${OFX_DIR}/include)
target_link_libraries(test_cli PRIVATE mr_cli mr_ops mr_synth_lib ${CMAKE_DL_LIBS} Threads::Threads)
set_target_properties(test_cli PROPERTIES BUILD_RPATH $<TARGET_FILE_DIR:OpenImageIO::OpenImageIO>)
add_dependencies(test_cli matterefine_run ${BUNDLE_NAME})
add_test(NAME cli_files COMMAND test_cli ${CMAKE_CURRENT_BINARY_DIR}/test_cli_files)
set_tests_properties(cli_files PROPERTIES LABELS smoke)
add_test(NAME cli_plugin COMMAND test_cli ${CMAKE_CURRENT_BINARY_DIR}/test_cli_work
  ${BUNDLE_DIR}/Contents/${MR_ARCH_DIR}/${BUNDLE_NAME}.ofx $<TARGET_FILE:matterefine_run>)
set_tests_properties(cli_plugin PROPERTIES LABELS slow)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME cli_contract COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli.py
    $<TARGET_FILE:matterefine_run> $<TARGET_FILE:mr_synth>)
  set_tests_properties(cli_contract PROPERTIES LABELS slow)
endif()
