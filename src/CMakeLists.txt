configure_file(core/Version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/bl/Version.h @ONLY)

# --- core: Qt-free foundation (logging, settings, paths, crash handling) ----------------------------
add_library(bl_core STATIC
    core/Log.cpp
    core/Paths.cpp
    core/Settings.cpp
    core/SixAxis.cpp         core/SixAxis.h
    core/CrashHandler.cpp    core/CrashHandler.h
    core/Release.cpp         core/Release.h
    core/ProcessInfo.cpp     core/ProcessInfo.h
    core/ProblemReport.cpp   core/ProblemReport.h
    core/SafeFile.cpp        core/SafeFile.h
    core/CheckSum.cpp        core/CheckSum.h
    core/Units.cpp           core/Units.h
    core/Expression.cpp      core/Expression.h
    core/UndoHistory.h)
add_library(bl::core ALIAS bl_core)
target_include_directories(bl_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(bl_core
    PUBLIC  bl::options spdlog::spdlog nlohmann_json::nlohmann_json
    PRIVATE $<$<PLATFORM_ID:Windows>:dbghelp> $<$<PLATFORM_ID:Windows>:psapi> $<$<PLATFORM_ID:Windows>:user32>)
set_target_properties(bl_core PROPERTIES AUTOMOC OFF)

# --- sketch: 2D sketch model and constraint solver (Qt- and OCCT-free) --------------------------------
add_library(bl_sketch STATIC
    sketch/Sketch.cpp        sketch/Sketch.h
    sketch/SketchJson.cpp
    sketch/Solver.cpp        sketch/Solver.h
    sketch/Spline.cpp        sketch/Spline.h
    sketch/Operations.cpp sketch/Operations.h
    sketch/Dxf.cpp           sketch/Dxf.h
    sketch/Svg.cpp           sketch/Svg.h
    sketch/Geometry.cpp      sketch/Geometry.h)
add_library(bl::sketch ALIAS bl_sketch)
target_link_libraries(bl_sketch PUBLIC bl::core Eigen3::Eigen)
set_target_properties(bl_sketch PROPERTIES AUTOMOC OFF)

# --- kernel: OCCT services (import/export, later naming + shape cache) ----------------------------
add_library(bl_kernel STATIC
    kernel/Import.cpp        kernel/Import.h
    kernel/MeshImport.cpp    kernel/MeshImport.h
    kernel/MeshSolid.cpp     kernel/MeshSolid.h
    kernel/Export.cpp        kernel/Export.h
    kernel/Thumbnail.cpp     kernel/Thumbnail.h
    kernel/StepAssembly.cpp  kernel/StepAssembly.h
    kernel/ShapeInfo.cpp
    kernel/Measure.cpp       kernel/Measure.h
    kernel/Analysis.cpp
    kernel/Analytic.cpp      kernel/Analytic.h
    kernel/Naming.cpp        kernel/Naming.h
    kernel/Inside.cpp        kernel/Inside.h
    kernel/Nearest.cpp       kernel/Nearest.h
    kernel/Plastic.cpp       kernel/Plastic.h
    kernel/Weld.cpp          kernel/Weld.h
    kernel/Primitives.cpp    kernel/Primitives.h
    kernel/SheetMetal.cpp    kernel/SheetMetal.h
    kernel/FaceEdit.cpp      kernel/FaceEdit.h
    kernel/Develop.cpp
    kernel/Rails.cpp         kernel/Rails.h
    kernel/Rib.cpp           kernel/RibDome.h
    kernel/Dome.cpp
    kernel/Joints.cpp        kernel/Joints.h
    kernel/Curves.cpp        kernel/Curves.h
    kernel/Threads.cpp       kernel/Threads.h
    kernel/Emboss.cpp        kernel/Emboss.h
    kernel/FaceIntegrals.cpp kernel/FaceIntegrals.h
    kernel/Mesher.cpp        kernel/Mesher.h
    kernel/PackageBody.cpp   kernel/PackageBody.h
    kernel/MeshMender.cpp    kernel/MeshMender.h
    kernel/Overlap.cpp       kernel/Overlap.h
    kernel/Features.cpp      kernel/Features.h
    kernel/RoundMaker.cpp    kernel/RoundMaker.h
    kernel/Setback.cpp       kernel/Setback.h
    kernel/Surfaces.cpp      kernel/Surfaces.h
    kernel/SurfaceTools.cpp
    kernel/SplitScale.cpp    kernel/SplitScale.h
    kernel/Faults.cpp        kernel/Faults.h
    kernel/Fonts.cpp         kernel/Fonts.h
    kernel/TextOrder.cpp     kernel/TextOrder.h)
add_library(bl::kernel ALIAS bl_kernel)
if(MSVC)
    # Faults in the geometry library become exceptions there, which needs asynchronous exception
    # handling in those files.
    set_source_files_properties(kernel/Import.cpp kernel/Faults.cpp PROPERTIES COMPILE_OPTIONS /EHa)
endif()
target_link_libraries(bl_kernel PUBLIC bl::core bl::occt bl::sketch
    PRIVATE Qt6::CorePrivate  # zip for 3MF
            Freetype::Freetype) # letter outlines (Fonts.cpp)
set_target_properties(bl_kernel PROPERTIES AUTOMOC OFF)

# --- electrical design and circuit boards (docs/ELECTRICAL.md 5.12) ------------------------------------
# A folder of these takes in every file it holds, so that work on several parts of it at once does not
# meet in this list. A folder with no sources yet is a library with nothing in it.
function(bl_add_folder name)
    file(GLOB_RECURSE sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${name}/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/${name}/*.h)
    if(sources)
        add_library(bl_${name} STATIC ${sources})
        target_link_libraries(bl_${name} PUBLIC ${ARGN})
    else()
        add_library(bl_${name} INTERFACE)
        target_link_libraries(bl_${name} INTERFACE ${ARGN})
    endif()
    add_library(bl::${name} ALIAS bl_${name})
endfunction()
bl_add_folder(planar bl::core)                    # copper geometry in whole nanometres
bl_add_folder(route bl::core Eigen3::Eigen)       # paths, bundles, lengths, flattening
bl_add_folder(fabrication bl::planar Qt6::Core)   # files for the board factory: writers, and readers in read/
set_target_properties(bl_planar bl_route bl_fabrication PROPERTIES AUTOMOC OFF)

# --- doc: documents, their models and undo history ---------------------------------------------------
add_library(bl_doc STATIC
    doc/Archive.cpp          doc/Archive.h
    doc/Rendering.cpp        doc/Rendering.h
    doc/Document.cpp         doc/Document.h
    doc/DocumentBase.cpp     doc/DocumentBase.h
    doc/JsonRefs.cpp         doc/JsonRefs.h
    doc/Connection.cpp       doc/Connection.h
    doc/ElectricalData.cpp   doc/ElectricalData.h
    doc/FindPins.cpp         doc/FindPins.h
    doc/PointFile.cpp        doc/PointFile.h
    doc/Route.cpp            doc/Route.h
    doc/RouteBranches.cpp    doc/RouteBranches.h
    doc/RoutePlan.cpp        doc/RoutePlan.h
    doc/RouteFile.cpp        doc/RouteFile.h
    doc/Fitting.cpp          doc/Fitting.h
    doc/FittingTable.cpp
    doc/Rebuild.cpp          doc/Rebuild.h
    doc/EdgeProjection.cpp   doc/EdgeProjection.h
    doc/Surface.cpp          doc/Surface.h
    doc/Plastic.cpp          doc/Plastic.h
    doc/Weld.cpp             doc/Weld.h
    doc/PatternLayout.cpp    doc/PatternLayout.h
    doc/ThinProfile.cpp      doc/ThinProfile.h
    doc/SheetRules.cpp       doc/SheetRules.h
    doc/PartExchange.cpp     doc/PartExchange.h
    doc/PointCloud.cpp       doc/PointCloud.h
    doc/CloudAlignment.cpp
    doc/Board.cpp            doc/Board.h
    doc/BoardShape.cpp       doc/BoardShape.h
    doc/BoardConnectors.cpp  doc/BoardConnectors.h
    doc/BoardFit.cpp         doc/BoardFit.h
    doc/PartFile.cpp         doc/PartFile.h
    doc/Thumbnail.cpp        doc/Thumbnail.h
    doc/Autosave.cpp         doc/Autosave.h
    doc/Materials.cpp        doc/Materials.h
    doc/Equations.cpp        doc/Equations.h
    doc/Configurations.cpp   doc/Configurations.h
    doc/Csv.cpp              doc/Csv.h
    doc/HoleTables.cpp       doc/HoleTables.h
    doc/ThreadTables.cpp     doc/ThreadTables.h
    doc/PartModel.h          doc/PartSnapshot.h
    doc/StoredBuild.cpp      doc/StoredBuild.h
    ${CMAKE_CURRENT_BINARY_DIR}/generated/BuildKey.cpp)
add_library(bl::doc ALIAS bl_doc)
# Another number when the code that builds parts changes: what files keep of a build counts no longer then.
file(GLOB building CONFIGURE_DEPENDS LIST_DIRECTORIES false kernel/*.cpp kernel/*.h doc/*.cpp doc/*.h sketch/*.cpp sketch/*.h
     core/Expression.* drawing/Projection.* drawing/Curves.* ${CMAKE_SOURCE_DIR}/cmake/ports/opencascade/*)
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/BuildKey.cpp
    COMMAND ${CMAKE_COMMAND} -DDIR=${CMAKE_CURRENT_SOURCE_DIR} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/generated/BuildKey.cpp
            -P ${CMAKE_SOURCE_DIR}/cmake/BuildKey.cmake
    DEPENDS ${building} ${CMAKE_SOURCE_DIR}/cmake/BuildKey.cmake
    COMMENT "Building the key of stored builds" VERBATIM)
qt_add_resources(bl_doc "sheet_rules" PREFIX "/" BASE "${CMAKE_SOURCE_DIR}/resources"
    FILES "${CMAKE_SOURCE_DIR}/resources/sheet-metal.json"
          "${CMAKE_SOURCE_DIR}/resources/appearances.json"
          "${CMAKE_SOURCE_DIR}/resources/stock-sections.json")
target_link_libraries(bl_doc PUBLIC bl::kernel bl::sketch bl::route Qt6::Core Qt6::Gui PRIVATE bl::fabrication bl::planar Qt6::CorePrivate)

# The same Qt-free reader and measurements build in the browser.
add_library(bl_web STATIC ../web/Model.cpp ../web/Model.h)
target_include_directories(bl_web PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(bl_web PUBLIC bl::kernel)
set_target_properties(bl_web PROPERTIES AUTOMOC OFF)

# --- assembly: assembly documents, mates and the mate solver ----------------------------------------
add_library(bl_assembly STATIC
    assembly/AssemblyDocument.cpp assembly/AssemblyDocument.h
    assembly/Motion.cpp          assembly/Motion.h
    assembly/CableMotion.cpp     assembly/CableMotion.h
    assembly/AssemblyExchange.cpp assembly/AssemblyExchange.h
    exchange/Slicer.cpp      exchange/Slicer.h
    exchange/Share.cpp       exchange/Share.h
    assembly/AssemblyFile.cpp     assembly/AssemblyFile.h
    assembly/AssemblyModel.cpp    assembly/AssemblyModel.h
    assembly/AssemblyRebuild.cpp  assembly/AssemblyRebuild.h
    assembly/Context.cpp          assembly/Context.h
    assembly/Bom.cpp              assembly/Bom.h
    assembly/Interference.cpp     assembly/Interference.h
    assembly/Mass.cpp             assembly/Mass.h
    assembly/MateGeometry.cpp     assembly/MateGeometry.h
    assembly/Plug.cpp             assembly/Plug.h
    assembly/MateSolver.cpp       assembly/MateSolver.h
    assembly/Mechanisms.cpp       assembly/Mechanisms.h
    assembly/SubAssembly.cpp      assembly/SubAssembly.h
    assembly/StandardParts.cpp    assembly/StandardParts.h
    assembly/Urdf.cpp             assembly/Urdf.h)
add_library(bl::assembly ALIAS bl_assembly)
target_link_libraries(bl_assembly PUBLIC bl::doc bl_web Eigen3::Eigen)
target_link_libraries(bl_assembly PRIVATE $<$<PLATFORM_ID:Windows>:ole32;shlwapi;shell32;uuid>)

# --- drawing: views, annotations, sheets and their files -------------------------------------------
add_library(bl_drawing STATIC
    drawing/Annotations.cpp     drawing/Annotations.h
    drawing/Arrange.cpp         drawing/Arrange.h
    drawing/AutoDimension.cpp   drawing/AutoDimension.h
    drawing/AutoDrawing.cpp     drawing/AutoDrawing.h
    drawing/HoleTable.cpp       drawing/HoleTable.h
    drawing/WholeParts.cpp      drawing/WholeParts.h
    drawing/Curves.cpp          drawing/Curves.h
    drawing/Display.cpp         drawing/Display.h
    drawing/DrawingDocument.cpp drawing/DrawingDocument.h
    drawing/DrawingFile.cpp     drawing/DrawingFile.h
    drawing/DrawingModel.cpp    drawing/DrawingModel.h
    drawing/SheetFormat.h
    drawing/HarnessView.cpp     drawing/HarnessView.h
    drawing/HarnessArrange.cpp  drawing/HarnessArrange.h
    drawing/DrawingRebuild.cpp  drawing/DrawingRebuild.h
    drawing/LineWork.cpp        drawing/LineWork.h
    drawing/Output.cpp          drawing/Output.h
    drawing/Package.cpp         drawing/Package.h
    drawing/PdfLinks.cpp        drawing/PdfLinks.h
    drawing/PartStudy.cpp       drawing/PartStudy.h
    drawing/Projection.cpp      drawing/Projection.h
    drawing/Zones.cpp           drawing/Zones.h)
add_library(bl::drawing ALIAS bl_drawing)
target_link_libraries(bl_drawing PUBLIC bl::assembly)

bl_add_folder(electrical bl::drawing bl::route)                       # wiring projects, symbols, schematic pages
file(GLOB symbols CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/resources/electrical/symbols/*.json)
qt_add_resources(bl_electrical "symbols" PREFIX "/" BASE "${CMAKE_SOURCE_DIR}/resources" FILES ${symbols})
qt_add_resources(bl_electrical "wires" PREFIX "/" BASE "${CMAKE_SOURCE_DIR}/resources"
    FILES "${CMAKE_SOURCE_DIR}/resources/electrical/wires.csv" "${CMAKE_SOURCE_DIR}/resources/electrical/cables.csv")
bl_add_folder(board bl::electrical bl::planar bl::fabrication)        # board designs: circuit, parts, layout, rules
file(GLOB_RECURSE starter_library CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/resources/electrical/library/*")
qt_add_resources(bl_board "starter_library" PREFIX "/" BASE "${CMAKE_SOURCE_DIR}/resources" FILES ${starter_library})
file(GLOB board_rules CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/resources/electrical/rules/*.json)
qt_add_resources(bl_board "board_rules" PREFIX "/" BASE "${CMAKE_SOURCE_DIR}/resources" FILES ${board_rules})
if(NOT MSVC) # arcs become the same points on every computer: each product and sum is rounded by itself (docs/adr/0017)
    target_compile_options(bl_board PRIVATE -ffp-contract=off)
endif()

# --- python: scripts, headless runs --------------------------------------------------------------------
add_library(bl_python STATIC
    python/Api.cpp           python/Api.h
    python/ApiAssembly.cpp
    python/ApiBoard.cpp      python/ApiBoardPage.h
    python/ApiBoardForm.cpp  python/ApiBoardNets.cpp  python/ApiCircuitCheck.cpp  python/ApiBoardConnectors.cpp  python/ApiBoardFiles.cpp
    python/ApiParts.cpp
    python/ApiBoardOutput.cpp
    python/ApiElectrical.cpp  python/ApiWiring.h  python/ApiWiringCheck.cpp  python/ApiChecks.h
    python/ApiBoardShape.cpp
    python/ApiRules.cpp
    python/ApiContext.cpp
    python/ApiDrawing.cpp
    python/ApiCopper.cpp
    python/ApiLayout.cpp     python/ApiLayout.h
    python/ApiMarks.cpp
    python/ApiLayoutUpdate.cpp
    python/ApiLibrary.cpp
    python/ApiFootprint.cpp
    python/ApiPart.cpp
    python/WriteCheck.cpp    python/WriteCheck.h
    python/ApiConfigurations.cpp
    python/ApiRendering.cpp
    python/ApiManufacturing.cpp
    python/ApiAnalysis.cpp
    python/ApiSheetMetal.cpp
    python/ApiConnection.cpp
    python/ApiRoute.cpp
    python/ApiSymbol.cpp
    python/ApiWeld.cpp
    python/ApiPlastic.cpp
    python/ApiSketch.cpp
    python/Headless.cpp      python/Headless.h
    python/Host.cpp          python/Host.h
    python/Interpreter.cpp   python/Interpreter.h)
add_library(bl::python ALIAS bl_python)
target_link_libraries(bl_python PUBLIC bl::drawing bl::board PRIVATE pybind11::embed)
if(NOT MSVC)
    set_target_properties(bl_python PROPERTIES CXX_VISIBILITY_PRESET hidden) # as pybind11's own types are
endif()
# Casting errors name the C++ type, which the API turns into words (castProblem in Api.cpp).
target_compile_definitions(bl_python PRIVATE PYBIND11_DETAILED_ERROR_MESSAGES)
set_target_properties(bl_python PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_options(bl_python PRIVATE /bigobj)
endif()
# --- mcp: the server assistants model through (PLAN.md 6.13) -----------------------------------------------
add_library(bl_mcp STATIC
    assistant/Config.cpp
    assistant/Connection.cpp assistant/Connection.h
    assistant/Conversation.cpp assistant/Conversation.h
    assistant/DemoServer.cpp assistant/DemoServer.h
    mcp/Headless.cpp         mcp/Headless.h
    mcp/Picture.cpp          mcp/Picture.h
    mcp/Server.cpp           mcp/Server.h
    mcp/Window.cpp           mcp/Window.h)
add_library(bl::mcp ALIAS bl_mcp)
target_link_libraries(bl_mcp PUBLIC bl::python Qt6::Network PRIVATE $<$<PLATFORM_ID:Windows>:advapi32>)
set_target_properties(bl_mcp PROPERTIES AUTOMOC OFF)

# The Python library next to the programs.
if(CMAKE_CROSSCOMPILING)
    set(_bl_python_home "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/python3")
else()
    get_filename_component(_bl_python_home "${Python_EXECUTABLE}" DIRECTORY)
endif()
set(BL_PYTHON_LIBRARY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/python/python${Python_VERSION_MAJOR}${Python_VERSION_MINOR}.zip")
add_custom_command(OUTPUT "${BL_PYTHON_LIBRARY}"
    COMMAND "${Python_EXECUTABLE}" -I "${CMAKE_SOURCE_DIR}/scripts/pack_python.py" "${_bl_python_home}"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/python"
    DEPENDS "${CMAKE_SOURCE_DIR}/scripts/pack_python.py" "${Python_EXECUTABLE}"
    COMMENT "Packing the Python library"
    VERBATIM)
add_custom_target(bl_python_library DEPENDS "${BL_PYTHON_LIBRARY}")
add_dependencies(bl_python bl_python_library)

# --- render: OCCT viewer inside Qt ------------------------------------------------------------------
add_library(bl_render STATIC
    render/AnalysisDisplay.cpp render/AnalysisDisplay.h
    render/OcctViewer.cpp
    render/ControllerMotion.cpp render/ControllerMotion.h
    render/ControllerInput.cpp render/ControllerInput.h
    render/Rendering.cpp
    render/Navigation.cpp    render/Navigation.h
    render/NativeWindow.cpp  render/NativeWindow.h
    render/OcctViewer.h
    render/SketchPresentation.cpp render/SketchPresentation.h)
add_library(bl::render ALIAS bl_render)
target_link_libraries(bl_render
    PUBLIC  bl::kernel bl::doc Qt6::Widgets Qt6::OpenGLWidgets
    PRIVATE Qt6::OpenGL $<$<PLATFORM_ID:Windows>:opengl32;hid;user32>)

# --- ui: main window and panels ---------------------------------------------------------------------
add_library(bl_ui STATIC
    ui/AssemblyTreePanel.cpp      ui/AssemblyTreePanel.h
    ui/MainWindowAssembly.cpp
    ui/MainWindowEditPart.cpp
    ui/SheetView.cpp         ui/SheetView.h
    ui/DrawingTreePanel.cpp  ui/DrawingTreePanel.h
    ui/DrawingDialogs.cpp    ui/DrawingDialogs.h
    ui/DrawingCommands.cpp   ui/DrawingCommands.h
    ui/AnnotationCommands.cpp ui/AnnotationCommands.h
    ui/MainWindowDrawing.cpp
    ui/PrintSheets.cpp ui/PrintSheets.h
    ui/Callout.cpp           ui/Callout.h
    ui/CommandRegistry.cpp   ui/CommandRegistry.h
    ui/Icons.cpp             ui/Icons.h
    ui/Theme.cpp             ui/Theme.h
    ui/CommandBar.cpp        ui/CommandBar.h
    ui/CommandPopup.cpp      ui/CommandPopup.h
    ui/KeyboardPage.cpp      ui/KeyboardPage.h
    ui/MainWindowContext.cpp
    ui/FeatureTreePanel.cpp  ui/FeatureTreePanel.h
    ui/ResourcePane.cpp      ui/ResourcePane.h
    ui/ViewHud.cpp           ui/ViewHud.h
    ui/PropertyPanel.cpp     ui/PropertyPanel.h
    ui/ConfirmCorner.cpp ui/ConfirmCorner.h
    ui/InteractiveCommand.h
    ui/DocumentView.cpp      ui/DocumentView.h
    ui/Manufacturing.cpp     ui/Manufacturing.h
    ui/Share.cpp             ui/Share.h
    ui/AnalysisCommand.cpp   ui/AnalysisCommand.h
    ui/MeasureCommand.cpp    ui/MeasureCommand.h
    ui/SectionCommand.cpp    ui/SectionCommand.h
    ui/SketchEditor.cpp      ui/SketchEditor.h
    ui/ExtrudeCommand.cpp    ui/ExtrudeCommand.h
    ui/ThinGroup.cpp         ui/ThinGroup.h
    ui/RevolveCommand.cpp    ui/RevolveCommand.h
    ui/EdgeFeatureCommand.cpp ui/EdgeFeatureCommand.h
    ui/SheetMetalCommand.cpp ui/SheetMetalCommand.h
    ui/PlasticCommand.cpp    ui/PlasticCommand.h
    ui/WeldCommand.cpp       ui/WeldCommand.h
    ui/PrimitiveCommand.cpp  ui/PrimitiveCommand.h
    ui/CurveCommand.cpp      ui/CurveCommand.h
    ui/RibDomeCommand.cpp    ui/RibDomeCommand.h
    ui/ThreadCommand.cpp     ui/ThreadCommand.h
    ui/JointCommand.cpp      ui/JointCommand.h
    ui/EmbossCommand.cpp     ui/EmbossCommand.h
    ui/ShellCommand.cpp      ui/ShellCommand.h
    ui/DraftCommand.cpp      ui/DraftCommand.h
    ui/PlaneCommand.cpp      ui/PlaneCommand.h
    ui/AxisPointCommand.cpp  ui/AxisPointCommand.h
    ui/BodyCommand.cpp       ui/BodyCommand.h
    ui/SplitScaleCommand.cpp ui/SplitScaleCommand.h
    ui/FaceEditCommand.cpp ui/FaceEditCommand.h
    ui/CsysCommand.cpp       ui/CsysCommand.h
    ui/RebuildIssuesDialog.cpp ui/RebuildIssuesDialog.h
    ui/BomDialog.cpp         ui/BomDialog.h
    ui/ComponentDragger.cpp  ui/ComponentDragger.h
    ui/LengthHandle.cpp ui/LengthHandle.h
    ui/InterferenceCommand.cpp ui/InterferenceCommand.h
    ui/MotionCommand.cpp ui/MotionCommand.h
    ui/MateCommand.cpp       ui/MateCommand.h
    ui/ComponentPatternCommand.cpp ui/ComponentPatternCommand.h
    ui/StandardPartCommand.cpp ui/StandardPartCommand.h
    ui/ExplodeCommand.cpp    ui/ExplodeCommand.h
    ui/MirrorCommand.cpp     ui/MirrorCommand.h
    ui/MoveComponentCommand.cpp ui/MoveComponentCommand.h
    ui/PatternCommand.cpp    ui/PatternCommand.h
    ui/HoleCommand.cpp       ui/HoleCommand.h
    ui/SweepLoftCommand.cpp  ui/SweepLoftCommand.h
    ui/SurfaceCommand.cpp    ui/SurfaceCommand.h
    ui/MaterialDialog.cpp    ui/MaterialDialog.h
    ui/RenderingDialog.cpp   ui/RenderingDialog.h
    ui/EquationsDialog.cpp   ui/EquationsDialog.h
    ui/ConfigurationsDialog.cpp ui/ConfigurationsDialog.h
    ui/HomePage.cpp          ui/HomePage.h
    ui/OptionsDialog.cpp     ui/OptionsDialog.h
    ui/Controller.cpp        ui/Controller.h
    ui/MainWindow.cpp        ui/MainWindow.h
    ui/HelpWindow.cpp        ui/HelpWindow.h
    ui/MainWindowBench.cpp
    ui/MainWindowMonkey.cpp
    ui/LongOperations.cpp    ui/LongOperations.h
    ui/MainWindowHelp.cpp
    ui/MainWindowLearn.cpp
    ui/TutorialPanel.cpp     ui/TutorialPanel.h
    ui/MainWindowScripts.cpp
    ui/AssistantLink.cpp     ui/AssistantLink.h
    ui/AssistantOptions.cpp  ui/AssistantOptions.h
    ui/AssistantPanel.cpp    ui/AssistantPanel.h
    ui/PythonConsole.cpp     ui/PythonConsole.h)
add_library(bl::ui ALIAS bl_ui)
file(GLOB_RECURSE electrical_ui CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/ui/electrical/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/ui/electrical/*.h
     ${CMAKE_CURRENT_SOURCE_DIR}/ui/board/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/ui/board/*.h)
target_sources(bl_ui PRIVATE ${electrical_ui})
target_link_libraries(bl_ui PUBLIC bl::render bl::drawing bl::python bl::mcp Qt6::Widgets Qt6::Svg Qt6::Concurrent
    PRIVATE Qt6::PrintSupport Qt6::Network bl::bench_models)
if(MSVC)
    # MainWindow.cpp outgrows the normal object format once the AddressSanitizer instruments it.
    target_compile_options(bl_ui PRIVATE /bigobj)
endif()

# --- app: executable --------------------------------------------------------------------------------
file(GLOB BL_ICON_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/resources/icons/*.svg)
set(BL_APP_RESOURCES "${CMAKE_SOURCE_DIR}/resources/app")
string(REPLACE "/" "\\\\" BL_APP_RESOURCES "${BL_APP_RESOURCES}")
set(BL_RC_NAME "BrokenLiquid")
set(BL_RC_DESCRIPTION "BrokenLiquid") # what Windows calls the program in "Open with"
configure_file(app/BrokenLiquid.rc.in ${CMAKE_CURRENT_BINARY_DIR}/generated/BrokenLiquid.rc @ONLY)
set(BL_RC_NAME "blcli")
set(BL_RC_DESCRIPTION "BrokenLiquid command line")
configure_file(app/BrokenLiquid.rc.in ${CMAKE_CURRENT_BINARY_DIR}/generated/blcli.rc @ONLY)

qt_add_executable(BrokenLiquid WIN32
    app/main.cpp
    app/SplashScreen.cpp     app/SplashScreen.h
    app/SingleInstance.cpp   app/SingleInstance.h
    app/BrokenLiquid.manifest
    ${CMAKE_CURRENT_BINARY_DIR}/generated/BrokenLiquid.rc)
qt_add_resources(BrokenLiquid "bl_resources"
    PREFIX "/"
    BASE ${CMAKE_SOURCE_DIR}/resources
    FILES
        ${CMAKE_SOURCE_DIR}/resources/themes/light.qss
        ${CMAKE_SOURCE_DIR}/resources/themes/dark.qss
        ${CMAKE_SOURCE_DIR}/resources/themes/check.svg
        ${CMAKE_SOURCE_DIR}/resources/help/basics.md
        ${CMAKE_SOURCE_DIR}/resources/help/controller.md
        ${CMAKE_SOURCE_DIR}/resources/help/component.md
        ${BL_ICON_FILES})
# The guides of docs/ are the help pages of the app as well.
qt_add_resources(BrokenLiquid "bl_guides"
    PREFIX "/help"
    BASE ${CMAKE_SOURCE_DIR}/docs
    FILES ${CMAKE_SOURCE_DIR}/docs/PYTHON.md)
file(GLOB acceptance_scripts CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tests/acceptance/*.py")
qt_add_resources(BrokenLiquid "acceptance"
    PREFIX "/acceptance"
    BASE "${CMAKE_SOURCE_DIR}/tests/acceptance"
    FILES ${acceptance_scripts})
target_link_libraries(BrokenLiquid PRIVATE bl::ui bl::python Qt6::Network)
set_target_properties(BrokenLiquid PROPERTIES OUTPUT_NAME "BrokenLiquid")

# --- Explorer's thumbnails: a COM DLL with nothing but Windows in it (shell/ThumbnailProvider.cpp) -------
if(WIN32)
    configure_file(shell/BrokenLiquidThumbnails.rc.in ${CMAKE_CURRENT_BINARY_DIR}/generated/BrokenLiquidThumbnails.rc @ONLY)
    add_library(BrokenLiquidThumbnails SHARED
        shell/ThumbnailProvider.cpp
        shell/ZipEntry.cpp       shell/ZipEntry.h
        shell/BrokenLiquidThumbnails.def
        ${CMAKE_CURRENT_BINARY_DIR}/generated/BrokenLiquidThumbnails.rc)
    target_include_directories(BrokenLiquidThumbnails PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(BrokenLiquidThumbnails PRIVATE bl::options shlwapi windowscodecs ole32)
    set_target_properties(BrokenLiquidThumbnails PROPERTIES AUTOMOC OFF)
    # Explorer's processes do not look beside the DLL for the C++ runtime, so it is linked in. Not
    # in the AddressSanitizer build, whose tests load the DLL into a program with the shared one.
    if(NOT BL_ASAN)
        set_target_properties(BrokenLiquidThumbnails PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endif()

# --- blcli: the command line program -------------------------------------------------------------------
add_executable(blcli cli/main.cpp app/BrokenLiquid.manifest ${CMAKE_CURRENT_BINARY_DIR}/generated/blcli.rc)
target_link_libraries(blcli PRIVATE bl::python bl::mcp)
set_target_properties(blcli PROPERTIES AUTOMOC OFF)
# The Python reference, which the MCP server gives out.
qt_add_resources(blcli "bl_cli_guides"
    PREFIX "/help"
    BASE ${CMAKE_SOURCE_DIR}/docs
    FILES ${CMAKE_SOURCE_DIR}/docs/PYTHON.md)

# Deploy Qt runtime (DLLs + platform/style/imageformat plugins) next to the exe after each build.
# vcpkg's app-local step already copies OCCT and other non-Qt DLLs.
if(WIN32 AND CMAKE_CROSSCOMPILING)
    # The host deployment tool looks beside itself for plugins. Take the target's copies.
    foreach(folder IN ITEMS iconengines imageformats platforms styles tls)
        add_custom_command(TARGET BrokenLiquid POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/Qt6/plugins/${folder}"
                "$<TARGET_FILE_DIR:BrokenLiquid>/${folder}" VERBATIM)
    endforeach()
elseif(WIN32 AND TARGET Qt6::windeployqt)
    add_custom_command(TARGET BrokenLiquid POST_BUILD
        COMMAND Qt6::windeployqt
            --no-translations --no-compiler-runtime --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler
            --skip-plugin-types generic,networkinformation --verbose 0
            $<TARGET_FILE:BrokenLiquid>
        COMMENT "Deploying Qt runtime")
endif()
