#[=======================================================================[.rst:
FindFFmpeg
----------

Finds FFmpeg development libraries (avformat, avcodec, avutil, swscale).
Search hints (no hardcoded machine paths):
  - FFMPEG_ROOT CMake variable or environment variable
  - CMAKE_PREFIX_PATH (e.g., vcpkg)
  - ${CMAKE_SOURCE_DIR}/third_party/ffmpeg
  - ${CMAKE_BINARY_DIR}/_deps/ffmpeg
  - pkg-config (if available)

Creates imported targets:
  FFmpeg::avformat
  FFmpeg::avcodec
  FFmpeg::avutil
  FFmpeg::swscale
  FFmpeg::FFmpeg (interface target aggregating all found components)

Also sets:
  FFmpeg_FOUND
  FFmpeg_INCLUDE_DIRS
  FFmpeg_LIBRARIES
  FFmpeg_RUNTIME_DLLS (Windows DLLs in bin/ if present)
#]=======================================================================]

include(FindPackageHandleStandardArgs)

set(_ffmpeg_hints "")
if(DEFINED FFMPEG_ROOT AND NOT "${FFMPEG_ROOT}" STREQUAL "")
    list(APPEND _ffmpeg_hints "${FFMPEG_ROOT}")
endif()
if(DEFINED ENV{FFMPEG_ROOT} AND NOT "$ENV{FFMPEG_ROOT}" STREQUAL "")
    list(APPEND _ffmpeg_hints "$ENV{FFMPEG_ROOT}")
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/third_party/ffmpeg")
    list(APPEND _ffmpeg_hints "${CMAKE_SOURCE_DIR}/third_party/ffmpeg")
endif()
if(EXISTS "${CMAKE_BINARY_DIR}/_deps/ffmpeg-src")
    list(APPEND _ffmpeg_hints "${CMAKE_BINARY_DIR}/_deps/ffmpeg-src")
endif()
if(EXISTS "${CMAKE_BINARY_DIR}/_deps/ffmpeg")
    list(APPEND _ffmpeg_hints "${CMAKE_BINARY_DIR}/_deps/ffmpeg")
endif()

find_package(PkgConfig QUIET)

set(_ffmpeg_components avformat avcodec avutil swscale swresample)
if(FFmpeg_FIND_COMPONENTS)
    set(_ffmpeg_components ${FFmpeg_FIND_COMPONENTS})
endif()

# Component header anchors
set(_ffmpeg_header_avformat   "libavformat/avformat.h")
set(_ffmpeg_header_avcodec    "libavcodec/avcodec.h")
set(_ffmpeg_header_avutil     "libavutil/avutil.h")
set(_ffmpeg_header_swscale    "libswscale/swscale.h")
set(_ffmpeg_header_swresample "libswresample/swresample.h")

set(FFmpeg_INCLUDE_DIRS "")
set(FFmpeg_LIBRARIES "")
set(_ffmpeg_required_vars "")

foreach(_comp IN LISTS _ffmpeg_components)
    set(_pc_name "lib${_comp}")
    if(PkgConfig_FOUND AND NOT _ffmpeg_hints)
        pkg_check_modules(PC_${_comp} QUIET ${_pc_name})
    endif()

    find_path(FFmpeg_${_comp}_INCLUDE_DIR
        NAMES "${_ffmpeg_header_${_comp}}"
        HINTS ${_ffmpeg_hints} ${PC_${_comp}_INCLUDE_DIRS}
        PATH_SUFFIXES include
    )

    find_library(FFmpeg_${_comp}_LIBRARY
        NAMES ${_comp}
        HINTS ${_ffmpeg_hints} ${PC_${_comp}_LIBRARY_DIRS}
        PATH_SUFFIXES lib lib64 bin
    )

    if(FFmpeg_${_comp}_INCLUDE_DIR AND FFmpeg_${_comp}_LIBRARY)
        set(FFmpeg_${_comp}_FOUND TRUE)
        list(APPEND FFmpeg_INCLUDE_DIRS "${FFmpeg_${_comp}_INCLUDE_DIR}")
        list(APPEND FFmpeg_LIBRARIES "${FFmpeg_${_comp}_LIBRARY}")

        if(NOT TARGET FFmpeg::${_comp})
            add_library(FFmpeg::${_comp} UNKNOWN IMPORTED)
            set_target_properties(FFmpeg::${_comp} PROPERTIES
                IMPORTED_LOCATION "${FFmpeg_${_comp}_LIBRARY}"
                INTERFACE_INCLUDE_DIRECTORIES "${FFmpeg_${_comp}_INCLUDE_DIR}"
            )
        endif()
    else()
        set(FFmpeg_${_comp}_FOUND FALSE)
    endif()

    list(APPEND _ffmpeg_required_vars FFmpeg_${_comp}_INCLUDE_DIR FFmpeg_${_comp}_LIBRARY)
    mark_as_advanced(FFmpeg_${_comp}_INCLUDE_DIR FFmpeg_${_comp}_LIBRARY)
endforeach()

list(REMOVE_DUPLICATES FFmpeg_INCLUDE_DIRS)

find_package_handle_standard_args(FFmpeg
    REQUIRED_VARS ${_ffmpeg_required_vars}
    HANDLE_COMPONENTS
)

if(FFmpeg_FOUND)
    if(NOT TARGET FFmpeg::FFmpeg)
        add_library(FFmpeg::FFmpeg INTERFACE IMPORTED)
        set_target_properties(FFmpeg::FFmpeg PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${FFmpeg_INCLUDE_DIRS}"
            INTERFACE_LINK_LIBRARIES "${FFmpeg_LIBRARIES}"
        )
    endif()

    set(FFmpeg_RUNTIME_DLLS "")
    if(WIN32)
        set(_ffmpeg_bin_candidates "")
        foreach(_hint IN LISTS _ffmpeg_hints)
            if(EXISTS "${_hint}/bin")
                list(APPEND _ffmpeg_bin_candidates "${_hint}/bin")
            endif()
        endforeach()
        if(FFmpeg_avcodec_LIBRARY)
            get_filename_component(_lib_dir "${FFmpeg_avcodec_LIBRARY}" DIRECTORY)
            get_filename_component(_root_dir "${_lib_dir}" DIRECTORY)
            if(EXISTS "${_root_dir}/bin")
                list(APPEND _ffmpeg_bin_candidates "${_root_dir}/bin")
            endif()
        endif()
        list(REMOVE_DUPLICATES _ffmpeg_bin_candidates)
        foreach(_bin_dir IN LISTS _ffmpeg_bin_candidates)
            foreach(_comp IN LISTS _ffmpeg_components)
                file(GLOB _found_dlls "${_bin_dir}/${_comp}-*.dll" "${_bin_dir}/${_comp}.dll")
                list(APPEND FFmpeg_RUNTIME_DLLS ${_found_dlls})
            endforeach()
        endforeach()
        list(REMOVE_DUPLICATES FFmpeg_RUNTIME_DLLS)
    endif()
endif()
