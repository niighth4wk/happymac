# portable.cmake - a folder that runs where it is copied
# Expects: SOURCE_DIR, PROGRAM, OUT, QT_LIB_DIR, TOOLCHAIN_BIN_DIR.
# The program keeps its settings in this folder, so it must stay writable.

file(MAKE_DIRECTORY "${OUT}")
file(COPY "${PROGRAM}" DESTINATION "${OUT}")
get_filename_component(program_name "${PROGRAM}" NAME)
message(STATUS "  ${program_name}")

# --- the notices --------------------------------------------------------------
# a download holds the program, what it loads, the notices and the licenses
file(COPY "${SOURCE_DIR}/LICENSE" DESTINATION "${OUT}")
# a source checkout keeps each download's notices under notices/
if(WIN32)
    set(platform windows)
else()
    set(platform linux)
endif()
set(notices "${SOURCE_DIR}/notices/${platform}/THIRD-PARTY-NOTICES.txt")
if(NOT EXISTS "${notices}")
    set(notices "${SOURCE_DIR}/THIRD-PARTY-NOTICES.txt")
endif()
file(COPY "${notices}" DESTINATION "${OUT}")
# only the licenses those notices name, and happymac's own
file(READ "${notices}" notices_text)
file(GLOB licenses RELATIVE "${SOURCE_DIR}/licenses" "${SOURCE_DIR}/licenses/*")
file(REMOVE_RECURSE "${OUT}/licenses")
foreach(license ${licenses})
    string(FIND "${notices_text}" "licenses/${license}" at)
    if(license STREQUAL "GPL-3.0.txt" OR NOT at EQUAL -1)
        file(COPY "${SOURCE_DIR}/licenses/${license}" DESTINATION "${OUT}/licenses")
    endif()
endforeach()

if(WIN32)
    # --- the toolchain's runtime: the two toolchains name it differently -----
    foreach(dll libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll)
        if(EXISTS "${TOOLCHAIN_BIN_DIR}/${dll}")
            file(COPY "${TOOLCHAIN_BIN_DIR}/${dll}" DESTINATION "${OUT}")
            message(STATUS "  ${dll}")
        endif()
    endforeach()
    # --- qt: the libraries and plugins the program loads ----------------------
    find_program(WINDEPLOYQT windeployqt HINTS "${QT_LIB_DIR}")
    if(NOT WINDEPLOYQT)
        message(FATAL_ERROR "windeployqt is not in ${QT_LIB_DIR}")
    endif()
    execute_process(
        COMMAND "${WINDEPLOYQT}" --no-translations --no-system-d3d-compiler
                --no-opengl-sw "${OUT}/${program_name}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE output)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "windeployqt failed:\n${output}")
    endif()
    message(STATUS "  Qt libraries and plugins")
else()
    # the qt libraries are the system's, or sit beside the program
    message(STATUS "  Qt libraries: not copied; the system's are used")
endif()
message(STATUS "portable folder: ${OUT}")
