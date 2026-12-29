# Architecture Decision Records

One file per decision that is expensive to reverse. Format: Context, Decision, Consequences,
Status. New ADRs copy [`0000-template.md`](0000-template.md) and take the next number.

| # | Decision | Status |
|---|---|---|
| [0001](0001-tech-stack.md) | C++20 + Qt 6 Widgets + Open CASCADE 8 + embedded Python | Accepted |
| [0002](0002-dependencies-via-vcpkg.md) | Dependencies from vcpkg (manifest, release-only dynamic triplet) | Accepted |
| [0003](0003-persistent-naming.md) | Persistent naming: generative names from OCCT history | Accepted (spike passed) |
| [0004](0004-drawing-hlr-edge-mapping.md) | Drawings: OCCT HLR + geometric 2D↔3D edge mapping | Accepted (spike passed) |
| [0005](0005-assembly-solver.md) | Assemblies: own Levenberg–Marquardt mate solver on Eigen | Accepted (spike passed) |
| [0006](0006-sketch-solver-planegcs.md) | Sketch solver: PlaneGCS | Superseded by 0007 |
| [0007](0007-sketch-solver-own.md) | Sketch solver: own minimum-norm Gauss–Newton on Eigen | Accepted (spike passed) |
| [0008](0008-native-file-format.md) | Native files: ZIP of JSON + BRep via Qt private zip | Accepted (amended by 0009) |
| [0009](0009-addons.md) | Add-ons: packed in the one installer, installed from within the app; files keep their data | Accepted |
| [0010](0010-embedded-python.md) | Python ships with the app; scripts work on the open documents | Accepted |
| [0011](0011-v1-breadth-and-kernel.md) | v1 widened by Phase 8; the kernel stays Open CASCADE | Accepted |
| [0012](0012-surface-bodies.md) | Surface bodies follow the topology of the built shape | Proposed |
| [0016](0016-copper-geometry.md) | Copper areas on the nanometre grid | Accepted (trial passed) |
| [0017](0017-board-design-document.md) | One file for a board: circuit, layout and the components used | Accepted |
| [0018](0018-electrical-project.md) | The wiring project owns connections between devices | Accepted |
| [0019](0019-connection-points.md) | Connection points: a feature of the part, with numbers on bodies from files | Accepted |
| [0020](0020-board-feature.md) | One Board feature with stable placement identities | Accepted (fixture trial passed) |
| [0021](0021-harness-as-a-part.md) | A harness is a part made in place | Accepted (trial passed) |
| [0022](0022-links-by-feature.md) | Links by feature across parts in an assembly | Accepted |
| [0023](0023-routing-clean-room.md) | Routing in a clean room | Accepted |
