# Phase 0 spikes: throwaway-quality programs that answer one risky question each.
# Results are written to <build>/spikes/out and summarised in docs/adr/.

set(BL_SPIKE_OUT ${CMAKE_BINARY_DIR}/spikes/out)
file(MAKE_DIRECTORY ${BL_SPIKE_OUT})

function(bl_add_spike name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE bl::kernel)
    target_compile_definitions(${name} PRIVATE BL_SPIKE_OUT="${BL_SPIKE_OUT}")
    set_target_properties(${name} PROPERTIES AUTOMOC OFF FOLDER spikes)
    if(BL_BUILD_TESTS)
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES RUN_SERIAL TRUE) # some hold a time limit
    endif()
endfunction()

bl_add_spike(spike_hlr_svg     hlr_svg/main.cpp)
bl_add_spike(spike_mate_solver mate_solver/main.cpp)
target_link_libraries(spike_mate_solver PRIVATE Eigen3::Eigen)
bl_add_spike(spike_naming      naming/main.cpp)
bl_add_spike(spike_shove       shove/main.cpp)
bl_add_spike(spike_sketch_solver sketch_solver/main.cpp)
target_link_libraries(spike_sketch_solver PRIVATE bl::sketch)

add_executable(spike_flatten flatten/main.cpp)
target_link_libraries(spike_flatten PRIVATE bl::route)
set_target_properties(spike_flatten PROPERTIES AUTOMOC OFF FOLDER spikes)

add_executable(spike_copper copper/main.cpp)
target_link_libraries(spike_copper PRIVATE bl::planar)
set_target_properties(spike_copper PROPERTIES AUTOMOC OFF FOLDER spikes)

# Requires a desktop OpenGL context. Run explicitly on the trial machine.
add_executable(spike_board_view board_view/main.cpp)
target_link_libraries(spike_board_view PRIVATE bl::ui)
set_target_properties(spike_board_view PROPERTIES AUTOMOC OFF FOLDER spikes)
