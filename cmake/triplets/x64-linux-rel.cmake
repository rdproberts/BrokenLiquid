# Linux: release-only, dynamically linked dependencies, as x64-windows-rel. Shared libraries keep
# Qt (LGPL-3) and OCCT (LGPL-2.1) replaceable by users; the AppImage carries them next to the
# programs, found through RPATH.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_BUILD_TYPE release)
set(VCPKG_CMAKE_SYSTEM_NAME Linux)
set(VCPKG_FIXUP_ELF_RPATH ON)
