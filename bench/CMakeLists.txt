# Benchmarks (PLAN.md 11.3).
#
# bl_bench_models: the models the benchmarks time, shared by the runner, the performance tests and
# the app's --bench mode. bl_bench: the runner (scripts/bench.ps1 drives it).
add_library(bl_bench_models STATIC
    BenchAssemblies.cpp      BenchAssemblies.h
    BenchModels.cpp          BenchModels.h)
add_library(bl::bench_models ALIAS bl_bench_models)
target_include_directories(bl_bench_models PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(bl_bench_models PUBLIC bl::doc bl::assembly bl::kernel bl::sketch)
set_target_properties(bl_bench_models PROPERTIES AUTOMOC OFF)

if(BL_BUILD_BENCH)
    add_executable(bl_bench main.cpp)
    target_link_libraries(bl_bench PRIVATE bl::bench_models)
    target_compile_definitions(bl_bench PRIVATE
        BL_BENCH_PARTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/parts"
        BL_BENCH_BUILD_TYPE="$<CONFIG>")
    set_target_properties(bl_bench PROPERTIES AUTOMOC OFF)
endif()
