# x265 for VVI: the vcpkg port, plus the 10-bit and 12-bit encoders inside the
# release library. The original only takes 8 bits, which reduces every HDR source.

vcpkg_from_bitbucket(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO multicoreware/x265_git
    REF "${VERSION}"
    SHA512 4b7d71f22f0a7f12ff93f9a01e361df2b80532cd8dac01b5465e63b5d8182f1a05c0289ad95f3aa972c963aa6cd90cb3d594f8b9a96f556a006cf7e1bdd9edda
    HEAD_REF master
    PATCHES
        disable-install-pdb.patch
        version.patch
        linkage.diff
        pkgconfig.diff
        pthread.diff
        compiler-target.diff
        neon.diff
        fix-cmake-4.patch
)

vcpkg_check_features(OUT_FEATURE_OPTIONS OPTIONS
    FEATURES
        tool   ENABLE_CLI
)

if(VCPKG_TARGET_ARCHITECTURE STREQUAL "x86" OR VCPKG_TARGET_ARCHITECTURE STREQUAL "x64")
    vcpkg_find_acquire_program(NASM)
    list(APPEND OPTIONS "-DNASM_EXECUTABLE=${NASM}")
    if(VCPKG_LIBRARY_LINKAGE STREQUAL "static" AND NOT VCPKG_TARGET_IS_WINDOWS AND NOT VCPKG_TARGET_IS_OSX)
        # x265 doesn't create sufficient PIC for asm, breaking usage
        # in shared libs, e.g. the libheif gdk pixbuf plugin.
        # Users can override this in custom triplets.
        list(APPEND OPTIONS "-DENABLE_ASSEMBLY=OFF")
    endif()
elseif(VCPKG_TARGET_IS_WINDOWS)
    list(APPEND OPTIONS "-DENABLE_ASSEMBLY=OFF")
endif()

string(COMPARE EQUAL "${VCPKG_LIBRARY_LINKAGE}" "dynamic" ENABLE_SHARED)

if(NOT ENABLE_SHARED)
    message(FATAL_ERROR "This port links the three bit depths into a shared library only")
endif()

# A list does not survive the way to the CMake of x265: one more variable
vcpkg_replace_string("${SOURCE_PATH}/source/CMakeLists.txt"
    "target_link_libraries(x265-shared \${EXTRA_LIB})"
    "target_link_libraries(x265-shared \${EXTRA_LIB} \${EXTRA_LIB_10BIT})")

# x265 fixes the bit depth when it is compiled: build the two others as static
# libraries first. The debug library, which nothing here ships, stays 8-bit.
if(DEFINED VCPKG_BUILD_TYPE)
    set(requested_build_type "${VCPKG_BUILD_TYPE}")
endif()
set(VCPKG_BUILD_TYPE release)
foreach(depth IN ITEMS 12 10)
    string(COMPARE EQUAL "${depth}" "12" main12)
    vcpkg_cmake_configure(
        SOURCE_PATH "${SOURCE_PATH}/source"
        LOGFILE_BASE "config-${depth}bit-${TARGET_TRIPLET}"
        OPTIONS
            ${OPTIONS}
            -DHIGH_BIT_DEPTH=ON
            -DMAIN12=${main12}
            -DEXPORT_C_API=OFF
            -DENABLE_SHARED=OFF
            -DENABLE_CLI=OFF
            -DENABLE_PIC=ON
            -DENABLE_LIBNUMA=OFF
            "-DVERSION=${VERSION}"
        MAYBE_UNUSED_VARIABLES
            ENABLE_LIBNUMA
    )
    vcpkg_cmake_build(TARGET x265-static LOGFILE_BASE "build-${depth}bit")
    file(GLOB built
        "${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-rel/*x265*${VCPKG_TARGET_STATIC_LIBRARY_SUFFIX}")
    list(LENGTH built built_count)
    if(NOT built_count EQUAL 1)
        message(FATAL_ERROR "Expected one ${depth}-bit x265 library, found: ${built}")
    endif()
    set(kept "${CURRENT_BUILDTREES_DIR}/x265-${depth}bit${VCPKG_TARGET_STATIC_LIBRARY_SUFFIX}")
    file(COPY_FILE "${built}" "${kept}")
    set(library_${depth}bit "${kept}")
endforeach()
# vcpkg tells an empty value from no value
if(DEFINED requested_build_type)
    set(VCPKG_BUILD_TYPE "${requested_build_type}")
else()
    unset(VCPKG_BUILD_TYPE)
endif()

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}/source"
    OPTIONS
        ${OPTIONS}
        -DENABLE_SHARED=${ENABLE_SHARED}
        -DENABLE_PIC=ON
        -DENABLE_LIBNUMA=OFF
        "-DVERSION=${VERSION}"
    OPTIONS_RELEASE
        "-DEXTRA_LIB=${library_12bit}"
        "-DEXTRA_LIB_10BIT=${library_10bit}"
        -DLINKED_10BIT=ON
        -DLINKED_12BIT=ON
    OPTIONS_DEBUG
        -DENABLE_CLI=OFF
    MAYBE_UNUSED_VARIABLES
        ENABLE_LIBNUMA
)

vcpkg_cmake_install()
vcpkg_copy_pdbs()
vcpkg_fixup_pkgconfig()

if("tool" IN_LIST FEATURES)
    vcpkg_copy_tools(TOOL_NAMES x265 AUTO_CLEAN)
endif()

if(VCPKG_TARGET_IS_WINDOWS AND VCPKG_LIBRARY_LINKAGE STREQUAL "dynamic")
    vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/x265.h" "#ifdef X265_API_IMPORTS" "#if 1")
endif()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/COPYING")
