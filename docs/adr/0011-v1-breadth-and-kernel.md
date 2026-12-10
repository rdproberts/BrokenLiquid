# 0011. v1 is widened by Phase 8; the kernel stays Open CASCADE

- **Status:** Accepted
- **Date:** 2026-12-10

## Context

Phases 0–7 built the v1 of PLAN.md: parts, assemblies, drawings, Python, MCP, updates, Linux.
There is no public beta, so what the first release lacks is what its first users meet. Free CAD
tools now commonly offer splines and sketch text, modelled threads, sheet metal, surfaces,
configurations, motion and rendering, and their users expect them. Most of these were in
FUTURE_FEATURES.md.

Two facts about the kernel changed since ADR 0001 chose Open CASCADE:

- In October 2026 NVIDIA released USD BRep under Apache-2.0. It contains SMLib, a NURBS B-rep
  kernel that had been sold commercially for many years (booleans, fillets, offsets, sweeps,
  healing, tessellation), in C++, with a Python API.
- Machine-assisted ports of large C++ kernels to Rust have started to appear. A pure-Rust CAD
  application is therefore possible now, which ADR 0001 ruled out because the Rust kernels of the
  time were early-stage.

## Decision

1. **The first release includes Phase 8 (PLAN.md §12.1).** FUTURE_FEATURES.md marks the items
   that moved. Phase 8 adds 40–60 weeks for one developer.
2. **The release rules of PLAN.md §11.6 apply from Phase 8 on:** old files keep rebuilding to the
   same result, no silent loss of references, few stable releases, startup that survives the
   graphics driver, safe updates, no unexplained slowdowns.
3. **The kernel stays Open CASCADE, the language C++.** Open CASCADE has thirty years of use
   behind it; the ports have weeks, and their own authors call them early. Our rebuilds meet the
   budgets of PLAN.md §11.2 on it. Changing kernel would mean rewriting persistent naming
   (ADR 0003), drawings (ADR 0004) and every feature.
4. **SMLib is a reference, not a dependency.** Where Open CASCADE fails on a fillet, offset or
   boolean that SMLib handles, its algorithm (Apache-2.0) may be studied or a single operation
   borrowed in C++, with its notice. Each such use gets its own ADR.

## Consequences

- The first release moves out by roughly a year of one developer's work; in exchange it offers the
  breadth people expect, on top of its speed, its drawings and stable files.
- The benchmark set gains the Phase 8 parts and assemblies (PLAN.md §12), so new features cannot
  slow down the old ones unnoticed.
- The kernel question is reopened only by evidence: a class of models that Open CASCADE cannot
  build and another kernel can, or a Rust kernel that passes our benchmark parts, fuzz tests and
  naming tests at comparable speed.
