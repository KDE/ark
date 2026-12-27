# Find libsquashfs (from squashfs-tools-ng) library and headers
#
# The module defines the following variables:
#
# ::
#
#   LibSquashFS_FOUND             - true if libsquashfs was found
#   LibSquashFS_INCLUDE_DIRS      - include search path
#   LibSquashFS_LIBRARIES         - libraries to link
#   LibSquashFS_VERSION           - libsquashfs 3-component version number

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_LIBSQUASHFS QUIET libsquashfs1)
endif()

set(LibSquashFS_VERSION ${PC_LIBSQUASHFS_VERSION})

find_path(LibSquashFS_INCLUDE_DIR sqfs/super.h
  HINTS ${PC_LIBSQUASHFS_INCLUDEDIR} ${PC_LIBSQUASHFS_INCLUDE_DIRS})

find_library(LibSquashFS_LIBRARIES
  NAMES squashfs
  HINTS ${PC_LIBSQUASHFS_LIBDIR} ${PC_LIBSQUASHFS_LIBRARY_DIRS})

set(LibSquashFS_INCLUDE_DIRS ${LibSquashFS_INCLUDE_DIR})

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(LibSquashFS
                                  REQUIRED_VARS LibSquashFS_LIBRARIES LibSquashFS_INCLUDE_DIR
                                  VERSION_VAR LibSquashFS_VERSION)

if(LibSquashFS_FOUND AND NOT TARGET LibSquashFS::LibSquashFS)
    add_library(LibSquashFS::LibSquashFS UNKNOWN IMPORTED)
    set_target_properties(LibSquashFS::LibSquashFS PROPERTIES
        IMPORTED_LOCATION "${LibSquashFS_LIBRARIES}"
        INTERFACE_INCLUDE_DIRECTORIES "${LibSquashFS_INCLUDE_DIRS}"
    )
endif()

mark_as_advanced(LibSquashFS_INCLUDE_DIR LibSquashFS_LIBRARIES)
