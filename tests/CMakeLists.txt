find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

add_executable(bl_tests
    test_command_bar.cpp
    test_safe_file.cpp
    test_stored_results.cpp
    test_settings.cpp
    test_paths.cpp
    test_kernel.cpp
    test_units.cpp
    test_thumbnail.cpp
    test_undo.cpp
    test_measure.cpp
    test_web.cpp ../web/Checks.cpp
    test_analysis.cpp
    test_document.cpp
    test_drawing.cpp
    test_drawing_views.cpp
    test_sketch_solver.cpp
    test_sketch_operations.cpp
    test_sketch_splines.cpp
    test_sketch_ellipses.cpp
    test_sketch_text.cpp
    test_sketch_patterns.cpp
    test_sketch_found_relations.cpp
    test_sketch_files.cpp
    test_curves.cpp
    test_threads.cpp
    test_emboss.cpp
    test_mesh_solid.cpp
    test_manufacturing.cpp
    test_joints.cpp
    test_problem_report.cpp
    test_navigation.cpp
    test_controller.cpp
    test_standard_parts.cpp
    test_dxf.cpp
    test_features.cpp
    test_thin.cpp
    test_sheet_metal.cpp
    test_naming.cpp
    test_export.cpp
    test_autosave.cpp
    test_shell.cpp
    test_draft.cpp
    test_plane.cpp
    test_mirror.cpp
    test_pattern.cpp
    test_curve_fill.cpp
    test_hole.cpp
    test_sweep_loft.cpp
    test_primitives.cpp
    test_plastic.cpp
    test_weld.cpp
    test_setback.cpp
    test_rib_dome.cpp
    test_material.cpp
    test_rendering.cpp
    test_equations.cpp
    test_reference_geometry.cpp
    test_combine_move.cpp
    test_split_scale.cpp
    test_face_edit.cpp
    test_surfaces.cpp
    test_benchmark_parts.cpp
    test_file_fuzz.cpp
    test_file_compat.cpp
    test_assembly.cpp
    test_motion.cpp
    test_benchmark_assemblies.cpp
    test_mate_solver.cpp
    test_step_fuzz.cpp
    test_python.cpp
    test_mcp.cpp
    test_assistant.cpp
    test_release.cpp
    test_performance.cpp
    test_shell_thumbnails.cpp
    ${CMAKE_SOURCE_DIR}/src/shell/ZipEntry.cpp)
file(GLOB electrical_tests CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/electrical/*.cpp)
target_sources(bl_tests PRIVATE ${electrical_tests})
# Qt6::CorePrivate: the fuzz test reads and writes .blpart containers (QZipReader/QZipWriter).
target_link_libraries(bl_tests PRIVATE bl::kernel bl::doc bl::assembly bl::drawing bl::python bl::mcp bl::render bl::sketch bl::board bl::bench_models Qt6::CorePrivate GTest::gtest GTest::gtest_main)
target_compile_definitions(bl_tests PRIVATE BL_BENCH_PARTS="${CMAKE_SOURCE_DIR}/bench/parts"
                                            BL_ACCEPTANCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/acceptance"
                                            BL_CASES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/cases"
                                            BL_GOLDEN="${CMAKE_SOURCE_DIR}/tests/golden"
                                            BL_DOCS="${CMAKE_SOURCE_DIR}/docs")
set_target_properties(bl_tests PROPERTIES AUTOMOC OFF)
add_dependencies(bl_tests blcli) # The wiring report test runs the command line program.
if(WIN32) # test_shell_thumbnails.cpp loads it as Explorer does
    add_dependencies(bl_tests BrokenLiquidThumbnails)
    target_link_libraries(bl_tests PRIVATE shlwapi ole32)
endif()

# DISCOVERY_MODE PRE_TEST: the exe needs OCCT DLLs next to it, which vcpkg copies post-build.
gtest_discover_tests(bl_tests DISCOVERY_MODE PRE_TEST)
