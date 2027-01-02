# What check.ps1 runs for which files (PLAN.md 11.3).
#
# Rules: the first one whose pattern matches a changed file says which areas the file belongs to. A file that no rule
# matches runs everything, so a new folder is never skipped unnoticed; Areas = @() means there is nothing to run.
# Areas: Tests are GoogleTest patterns, Cases are files of tests/cases, Bench are parts of benchmark names,
# App = $true adds the app's own benchmarks, and Areas takes in other areas.
#
# check.ps1 stops when something named here no longer exists. A new feature needs a line only where it does not fit an
# area that is there. The acceptance models, which take longest, run with -All and when they are changed themselves.
@{
    Areas = @{
        commandBar = @{ Tests = 'CommandBar.*' }
        core      = @{ Tests = 'Units.*', 'Expression.*', 'UndoHistory.*', 'SafeFile.*', 'CheckSum.*', 'Settings.*', 'Paths.*',
                               'ProblemReport.*', 'Release.*', 'Crash.*' }
        # Every change to the kernel or the document runs this one: ten whole parts, their files and what is kept in them,
        # and parts made, saved and drawn from beginning to end.
        model     = @{ Tests = 'BenchmarkParts.*', 'StoredResults.*', 'Document.*', 'PartFile.*',
                               'Python.MakesAPartSavesAndDrawsIt', 'Python.TheGuidesExamplesRun'
                       Bench = 'parts.', 'rebuild.50-features' }
        equations = @{ Tests = 'Equations.*', 'Expression.*', 'Configuration.*'; Cases = 'configurations', 'scripting' }
        files     = @{ Tests = 'FileFuzz.*', 'PartFile.*', 'SketchFile*', 'Autosave.*', 'SafeFile.*', 'StoredResults.*', '*ShellThumbnails.*'
                       Cases = 'scripting'; Bench = 'file.' }

        sketch    = @{ Tests = 'Sketch*', 'Dxf.*', 'Curves.*', 'Performance.*'; Cases = 'sketch'; Bench = 'sketch.', 'rebuild.sheet-' }
        letters   = @{ Tests = 'SketchText.*', 'Emboss.*'; Cases = 'sketch', 'sweeps', 'features'; Bench = 'sketch.text', 'rebuild.emboss' }

        solids    = @{ Tests = 'Features.*', 'Primitives.*', 'Combine.*', 'MoveBody.*', 'SplitScale.*', 'Thin.*', 'Rib.*', 'Dome.*'
                       Cases = 'solids', 'features'
                       Bench = 'rebuild.primitives', 'rebuild.thin', 'rebuild.split-scale', 'rebuild.rib-web-dome' }
        rounds    = @{ Tests = 'Features.*', 'Setback.*', 'Shell.*', 'Draft.*'; Cases = 'features', 'solids', 'shells'
                       Bench = 'rebuild.fillet' }
        sweeps    = @{ Tests = 'Sweep.*', 'Loft.*', 'SweepLoft.*', 'CurveFeature.*', 'Curves.*'; Cases = 'sweeps'; Bench = 'rebuild.curves' }
        patterns  = @{ Tests = 'Pattern.*', 'CurveFill.*', 'Mirror.*'; Cases = 'features', 'instances'
                       Bench = 'rebuild.holes-', 'rebuild.pins-', 'rebuild.curve-fill' }
        holes     = @{ Tests = 'Hole.*', 'Threads.*', 'ThreadFeature.*'; Cases = 'fasteners'; Bench = 'rebuild.threads', 'rebuild.holes-' }
        planes    = @{ Tests = 'Reference*', 'CoordinateSystem.*', 'Plane.*'; Cases = 'naming' }
        naming    = @{ Tests = 'EdgeNaming.*', 'NamingTorture.*', 'Features.*'; Cases = 'naming' }
        faces     = @{ Tests = 'FaceEdit.*'; Cases = 'faces'; Bench = 'rebuild.face-edits' }
        surfaces  = @{ Tests = 'Surfaces.*'; Cases = 'surfaces'; Bench = 'rebuild.surfaces', 'rebuild.trimmed-sheets' }
        sheet     = @{ Tests = 'SheetMetal.*'; Cases = 'sheetmetal'; Bench = 'sheet.', 'rebuild.sheet-enclosure' }
        plastic   = @{ Tests = 'Plastic.*', 'Rib.*'; Cases = 'fabrication'; Bench = 'rebuild.plastic-housing' }
        weld      = @{ Tests = 'Weld.*'; Cases = 'fabrication'; Bench = 'rebuild.weld-table' }
        joints    = @{ Tests = 'Joints.*'; Cases = 'fabrication'; Bench = 'rebuild.joints' }
        modelling = @{ Areas = 'model', 'solids', 'rounds', 'sweeps', 'patterns', 'holes', 'planes', 'naming', 'faces', 'surfaces',
                               'sheet', 'plastic', 'weld', 'joints', 'letters', 'equations' }

        measure   = @{ Tests = 'Analysis.*', 'Measure.*', 'ShapeInfo.*', 'MassProperties.*', 'Materials.*', 'Inside.*'; Cases = 'shells'
                       Bench = 'analysis.' }
        meshes    = @{ Tests = 'Export.*', 'MeshSolid.*', 'Thumbnail.*'; Cases = 'exchange'; Bench = 'mesh.', 'file.import' }
        exchange  = @{ Tests = 'StepIO.*', '*StepFuzz.*', 'Export.*'; Cases = 'exchange'; Bench = 'file.import' }
        making    = @{ Tests = 'Manufacturing.*'; Cases = 'exchange'; Bench = 'manufacturing.' }

        assembly  = @{ Tests = 'Assembly.*', 'Context.*', 'BenchmarkAssemblies.*', 'MateSolver.*', 'Configuration.*'
                       Cases = 'assembly', 'mates', 'instances'; Bench = 'assembly.' }
        motion    = @{ Tests = 'Motion.*', 'MateSolver.*'; Cases = 'motion', 'mates'; Bench = 'assembly.motion', 'assembly.drag' }
        standard  = @{ Tests = 'StandardParts.*'; Cases = 'fasteners', 'assembly'; Bench = 'assembly.standard' }
        web       = @{ Tests = 'WebViewer.*'; Bench = 'assembly.share' }
        views     = @{ Tests = 'DrawingViews.*', 'DrawingCurves.*'; Cases = 'drawing_slow_*' } # how lines are found
        drawing   = @{ Tests = 'Drawing*', 'Configuration.*'; Cases = 'drawing'; Bench = 'drawing.' }

        # Electrical design and circuit boards (docs/ELECTRICAL.md): suites are named after the folder of src they test.
        planar     = @{ Tests = 'Planar*.*'; Bench = 'planar.' }
        electrical = @{ Tests = 'Electrical*.*' }
        route      = @{ Tests = 'Route*.*'; Bench = 'route.' }
        board      = @{ Tests = 'Board*.*'; Bench = 'board.' }
        fabrication = @{ Tests = 'Fabrication*.*'; Bench = 'fabrication.' }

        python    = @{ Tests = 'Python.*'; Cases = 'scripting' }
        assistant = @{ Tests = 'Mcp.*', 'Assistant.*' }
        view      = @{ Tests = 'Rendering.*', 'Navigation.*', 'Controller.*'; Bench = 'render.'; App = $true }
        app       = @{ App = $true }
        cases     = @{ Tests = '*PythonCases.*' }
        guards    = @{ Tests = 'Performance.*', 'BenchmarkParts.*', 'BenchmarkAssemblies.*' }
    }

    Rules = @(
        # What everything is built from or with.
        @{ Files = '^(vcpkg(-configuration)?\.json|CMakeLists\.txt|CMakePresets\.json|cmake/(ports|triplets)/)'; Areas = 'everything' }
        @{ Files = '^cmake/BuildKey'; Areas = 'model', 'files' }
        @{ Files = '^(src|tests|bench|spikes)/CMakeLists\.txt$'; Areas = @() } # that it builds is the test

        # Words, pictures and scripts.
        @{ Files = '^docs/PYTHON\.md$'; Areas = 'python' }
        @{ Files = '^(docs/|README\.md$|LICENSE$|installer/|tools/|spikes/|\.(git|clang|editorconfig))'; Areas = @() }
        @{ Files = '^scripts/(pack_python|python_reference)\.py$'; Areas = 'python' }
        @{ Files = '^scripts/'; Areas = @() }
        @{ Files = '^resources/sheet-metal'; Areas = 'sheet' }
        @{ Files = '^resources/stock-sections'; Areas = 'weld' }
        @{ Files = '^resources/appearances'; Areas = 'view' }
        @{ Files = '^resources/help/'; Areas = 'assistant' }
        @{ Files = '^resources/electrical/rules/'; Areas = 'board' }
        @{ Files = '^resources/electrical/'; Areas = 'electrical' }
        @{ Files = '^src/ui/CommandBar|^resources/themes/|^resources/icons/more\.svg$'; Areas = 'commandBar' }
        @{ Files = '^resources/'; Areas = @() }
        @{ Files = '^web/'; Areas = 'web' }

        @{ Files = '^src/core/(Units|Expression)\.'; Areas = 'core', 'model', 'equations', 'measure', 'drawing', 'web' }
        @{ Files = '^src/core/Shared(Blocks|Map)\.'; Areas = 'board' }
        @{ Files = '^src/core/'; Areas = 'core', 'files' }

        @{ Files = '^src/sketch/(Svg|Dxf|SketchJson|LeftOut)\.'; Areas = 'sketch', 'files', 'making' }
        @{ Files = '^src/sketch/'; Areas = 'sketch', 'letters', 'model' }

        @{ Files = '^src/kernel/PackageBody\.'; Areas = 'board' }
        @{ Files = '^src/kernel/(RoundMaker|Setback)\.'; Areas = 'model', 'rounds', 'letters', 'plastic' }
        @{ Files = '^src/kernel/(Emboss|Fonts|TextOrder)\.'; Areas = 'model', 'letters', 'drawing' }
        @{ Files = '^src/kernel/(Primitives|Dome|Rib|RibDome|SplitScale)\.'; Areas = 'model', 'solids' }
        @{ Files = '^src/kernel/(Curves|Rails)\.'; Areas = 'model', 'sweeps', 'surfaces' }
        @{ Files = '^src/kernel/Threads\.'; Areas = 'model', 'holes', 'standard' }
        @{ Files = '^src/kernel/FaceEdit\.'; Areas = 'model', 'faces', 'rounds' }
        @{ Files = '^src/kernel/(Surfaces|SurfaceTools)\.'; Areas = 'model', 'surfaces', 'sweeps' }
        @{ Files = '^src/kernel/(SheetMetal|Develop)\.'; Areas = 'model', 'sheet' }
        @{ Files = '^src/kernel/Plastic\.'; Areas = 'model', 'plastic' }
        @{ Files = '^src/kernel/Weld\.'; Areas = 'model', 'weld' }
        @{ Files = '^src/kernel/Joints\.'; Areas = 'model', 'joints' }
        @{ Files = '^src/kernel/(Mesher|MeshMender|Export|MeshImport|MeshSolid|Thumbnail)\.'; Areas = 'model', 'meshes', 'web' }
        @{ Files = '^src/kernel/(Import|Analytic|StepAssembly)\.'; Areas = 'model', 'exchange', 'meshes', 'faces' }
        @{ Files = '^src/kernel/(Analysis|Measure|Nearest)\.'; Areas = 'measure', 'making' }
        @{ Files = '^src/kernel/(ShapeInfo|FaceIntegrals|Inside|Overlap)\.'; Areas = 'modelling', 'measure' }
        @{ Files = '^src/kernel/'; Areas = 'modelling', 'measure', 'meshes' } # Features, Naming, Faults and what is new

        @{ Files = '^src/doc/(Materials|Section)\.'; Areas = 'model', 'measure', 'files' }
        @{ Files = '^src/doc/Rendering\.'; Areas = 'model', 'view' }
        @{ Files = '^src/doc/(Board|CloudAlignment|PointCloud)\.'; Areas = 'making' }
        @{ Files = '^src/doc/(SheetRules)\.'; Areas = 'model', 'sheet' }
        @{ Files = '^src/doc/Weld\.'; Areas = 'model', 'weld' }
        @{ Files = '^src/doc/Plastic\.'; Areas = 'model', 'plastic' }
        @{ Files = '^src/doc/Surface\.'; Areas = 'model', 'surfaces' }
        @{ Files = '^src/doc/ThinProfile\.'; Areas = 'model', 'solids' }
        @{ Files = '^src/doc/PatternLayout\.'; Areas = 'model', 'patterns', 'assembly' }
        @{ Files = '^src/doc/(HoleTables|ThreadTables)\.'; Areas = 'model', 'holes', 'standard' }
        @{ Files = '^src/doc/(Configurations|Equations)\.'; Areas = 'model', 'equations', 'files' }
        @{ Files = '^src/doc/(Connection|FindPins|PointFile|ElectricalData)\.'; Areas = 'model', 'electrical' }
        @{ Files = '^src/doc/Route(File|Branches|Plan)?\.'; Areas = 'model', 'route', 'files', 'assembly' }
        @{ Files = '^src/doc/Fitting(Table)?\.'; Areas = 'model', 'standard', 'files', 'electrical' }
        @{ Files = '^src/doc/Board(Shape(File)?|Fit|Print)\.'; Areas = 'model', 'board', 'files', 'assembly' }
        @{ Files = '^src/doc/Csv\.'; Areas = 'equations', 'electrical' }
        @{ Files = '^src/doc/(Archive|Autosave|PartFile|JsonRefs|StoredBuild|Thumbnail|PartSnapshot)\.'; Areas = 'model', 'files', 'equations', 'assembly' }
        @{ Files = '^src/doc/PartExchange\.'; Areas = 'model', 'exchange', 'meshes' }
        @{ Files = '^src/doc/EdgeProjection\.'; Areas = 'model', 'sketch', 'naming' }
        @{ Files = '^src/doc/DocumentTypes\.'; Areas = 'electrical', 'files' }
        @{ Files = '^src/doc/'; Areas = 'modelling', 'files' } # Rebuild, PartModel, Document and what is new

        @{ Files = '^src/assembly/(Motion|Mechanisms)\.'; Areas = 'assembly', 'motion' }
        @{ Files = '^src/assembly/CableMotion\.'; Areas = 'assembly', 'motion', 'route' }
        @{ Files = '^src/assembly/StandardParts\.'; Areas = 'standard' }
        @{ Files = '^src/assembly/AssemblyExchange\.'; Areas = 'assembly', 'exchange', 'web' }
        @{ Files = '^src/assembly/(Bom|AssemblyModel|AssemblyRebuild|AssemblyDocument)\.'; Areas = 'assembly', 'motion', 'standard', 'drawing' }
        @{ Files = '^src/assembly/'; Areas = 'assembly', 'motion' }
        @{ Files = '^src/drawing/(Projection|Curves|LineWork)\.'; Areas = 'drawing', 'views' }
        @{ Files = '^src/drawing/'; Areas = 'drawing' }
        @{ Files = '^src/planar/'; Areas = 'planar', 'board' }
        @{ Files = '^src/electrical/'; Areas = 'electrical', 'board' }
        @{ Files = '^src/route/'; Areas = 'route', 'electrical' }
        @{ Files = '^src/board/(Solid(Board|Document)|BodyModel)\.'; Areas = 'board', 'assembly', 'drawing' } # a board as a component
        @{ Files = '^src/board/'; Areas = 'board' }
        @{ Files = '^src/fabrication/'; Areas = 'fabrication', 'board', 'making' }
        @{ Files = '^src/exchange/'; Areas = 'exchange', 'web' }
        @{ Files = '^src/shell/'; Areas = 'files' }

        @{ Files = '^src/python/ApiSketch\.'; Areas = 'python', 'sketch' }
        @{ Files = '^src/python/ApiAssembly\.'; Areas = 'python', 'assembly', 'motion', 'standard' }
        @{ Files = '^src/python/ApiContext\.'; Areas = 'python', 'assembly' }
        @{ Files = '^src/python/ApiDrawing\.'; Areas = 'python', 'drawing' }
        @{ Files = '^src/python/ApiSheetMetal\.'; Areas = 'python', 'sheet' }
        @{ Files = '^src/python/ApiWeld\.'; Areas = 'python', 'weld' }
        @{ Files = '^src/python/ApiPlastic\.'; Areas = 'python', 'plastic' }
        @{ Files = '^src/python/ApiConfigurations\.'; Areas = 'python', 'equations' }
        @{ Files = '^src/python/ApiManufacturing\.'; Areas = 'python', 'making' }
        @{ Files = '^src/python/ApiAnalysis\.'; Areas = 'python', 'measure' }
        @{ Files = '^src/python/ApiRendering\.'; Areas = 'python', 'view' }
        @{ Files = '^src/python/Api(Board|BoardConnectors|BoardFiles|BoardForm|BoardNets|BoardOutput|BoardPage|BoardShape|CircuitCheck|Copper|Footprint|Layout|LayoutUpdate|Library|Marks|Parts|Rules)\.'; Areas = 'python', 'board' }
        @{ Files = '^src/python/Api(Checks|Connection|Electrical|Symbol|Wiring|WiringCheck)\.'; Areas = 'python', 'electrical' }
        @{ Files = '^src/python/Api(Route|Cuts)\.'; Areas = 'python', 'route', 'assembly' }
        @{ Files = '^src/python/ApiPart\.'; Areas = 'python', 'solids', 'rounds', 'sweeps', 'patterns', 'holes', 'surfaces', 'faces' }
        @{ Files = '^src/(python|cli)/'; Areas = 'python', 'assistant' }
        @{ Files = '^src/(mcp|assistant)/'; Areas = 'assistant' }

        # The window: no test links it. That it builds is checked here, how it looks and works in the app itself.
        @{ Files = '^src/(render|app)/'; Areas = 'view' }
        @{ Files = '^src/ui/(DocumentView|MainWindowBench)\.'; Areas = 'app' }
        @{ Files = '^src/ui/board/'; Areas = 'board' }
        @{ Files = '^src/ui/electrical/MakeComponent\.'; Areas = 'electrical', 'board' }
        @{ Files = '^src/ui/electrical/WiringExchange\.'; Areas = 'electrical', 'board' }
        @{ Files = '^src/ui/electrical/HarnessViewCommand\.'; Areas = 'drawing', 'route' }
        @{ Files = '^src/ui/electrical/Route(Branches|Along)Window\.'; Areas = 'route' }
        @{ Files = '^src/ui/electrical/RouteCutWindow\.'; Areas = 'route', 'electrical' }
        @{ Files = '^src/ui/(MotionCommand|electrical/CablePanel)\.'; Areas = 'assembly', 'motion', 'route' }
        @{ Files = '^src/ui/electrical/(Route(Command|Strokes)|HarnessPanel)\.'; Areas = 'route', 'electrical', 'assembly' }
        @{ Files = '^src/ui/electrical/(CanvasPage|DiagramPanel|ReportPanel|WiringWindow|Connection(Grid|Import|Tools)|ElectricalData|TableGrid|SymbolEditor|SymbolCanvas|PinTableDialog|WiringPanel|WiringCheckWindow)\.'; Areas = 'electrical' }
        @{ Files = '^src/ui/(electrical/FittingPanel|StandardPartCommand)\.'; Areas = 'standard', 'electrical' }
        @{ Files = '^src/ui/'; Areas = @() }

        # Tests and benchmarks: check.ps1 also adds the suites, cases and scenarios that were changed.
        @{ Files = '^tests/electrical/test_mate_targets\.'; Areas = 'electrical' }
        @{ Files = '^tests/cases/common\.py$'; Areas = 'cases' }
        @{ Files = '^tests/golden/'; Areas = 'drawing' }
        @{ Files = '^tests/(SketchFixtures|TimeLimits)\.h$'; Areas = 'sketch', 'guards' }
        @{ Files = '^tests/'; Areas = @() }
        @{ Files = '^bench/(BenchModels|BenchAssemblies)\.'; Areas = 'guards' }
        @{ Files = '^bench/parts/'; Areas = 'model', 'drawing' }
        @{ Files = '^bench/'; Areas = @() }
    )
}
