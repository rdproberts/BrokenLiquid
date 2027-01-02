cmake_minimum_required(VERSION 3.27)
project(BrowserViewer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_FLAGS_RELEASE "-Oz -DNDEBUG")
add_compile_options(-fwasm-exceptions -DOCCT_NO_PLUGINS)
add_link_options(-fwasm-exceptions -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=4MB)
add_library(geometry STATIC Model.cpp ../src/kernel/Measure.cpp ../src/kernel/ShapeInfo.cpp
                            ../src/kernel/Naming.cpp ../src/kernel/FaceIntegrals.cpp
                            ../src/core/Units.cpp)
target_include_directories(geometry PUBLIC ../src)
target_include_directories(geometry SYSTEM PUBLIC "${OCCT}/include/opencascade")
target_link_directories(geometry PUBLIC "${OCCT}/lib")
target_link_libraries(geometry PUBLIC TKBO TKPrim TKShHealing TKTopAlgo TKGeomAlgo TKBRep TKGeomBase
                                      TKG3d TKG2d TKMath TKernel)
add_executable(check Checks.cpp)
target_link_libraries(check PRIVATE geometry)
target_link_options(check PRIVATE -sENVIRONMENT=node)
add_executable(view Viewer.cpp)
# Keep the static initialiser that registers the mesh factory for shaded presentations.
target_link_libraries(view PRIVATE TKOpenGles TKV3d TKService -Wl,--whole-archive TKMesh
                                   -Wl,--no-whole-archive TKHLR geometry)
target_link_options(view PRIVATE -lembind -sENVIRONMENT=web -sMODULARIZE=1 -sEXPORT_NAME=loadViewer
                                 -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sFILESYSTEM=0)
set_target_properties(view PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${WEB_OUTPUT}")
