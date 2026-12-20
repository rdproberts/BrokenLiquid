# Use the SDK toolchain and static runtime settings from vcpkg.
include("${VCPKG_ROOT_DIR}/triplets/community/wasm32-emscripten.cmake")
set(VCPKG_BUILD_TYPE release)
set(VCPKG_CXX_FLAGS "-fwasm-exceptions")
set(VCPKG_C_FLAGS "-fwasm-exceptions")
set(VCPKG_LINKER_FLAGS "-fwasm-exceptions")
if(PORT STREQUAL "opencascade")
    # OCCT adds the transitive toolkits for these roots. No document or exchange framework.
    set(VCPKG_CMAKE_CONFIGURE_OPTIONS
        "-DBUILD_MODULE_ModelingAlgorithms=OFF"
        "-DBUILD_MODULE_Visualization=OFF"
        "-DBUILD_MODULE_ApplicationFramework=OFF"
        "-DBUILD_MODULE_DataExchange=OFF"
        "-DBUILD_ADDITIONAL_TOOLKITS=TKOpenGles TKV3d TKBO TKPrim"
        "-DBUILD_USE_PCH=ON"
        "-DCMAKE_CXX_FLAGS_RELEASE=-Oz -DNDEBUG")
endif()
