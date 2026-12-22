cmake_minimum_required(VERSION 3.21)
project(HappyMac LANGUAGES CXX)

# cmakelists file for happymac

# msys2's own cmake (pacman's "cmake", in /usr/bin) takes C:/... for a relative path
if(CMAKE_HOST_SYSTEM_NAME MATCHES "^(MSYS|CYGWIN)")
    message(FATAL_ERROR
        "This is MSYS2's POSIX CMake (${CMAKE_COMMAND}), which cannot use Windows paths "
        "such as C:/Qt. In the MINGW64 shell, install the MinGW one with "
        "\"pacman -S mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja\" and run "
        "/mingw64/bin/cmake, or remove the POSIX one with \"pacman -R cmake\".")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
# -O3: the 68040 machines run about 10-20% faster than at -O2
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG")

add_compile_options(-Wall -Wextra)
add_compile_definitions(HAPPYMAC_PUBLIC)

# --- core -------------------------------------------------------------------
add_library(happymac-core STATIC
    # core
    src/core/file_io.cpp
    src/core/rom_image.cpp
    src/core/version.cpp
    # machines: each family compiled once, behind MachineHost
    src/machines/create_machine.cpp
    src/machines/hosts_av.cpp
    src/machines/hosts_centris.cpp
    src/machines/hosts_compact.cpp
    src/machines/hosts_compact_late.cpp
    src/machines/hosts_duo.cpp
    src/machines/hosts_ii.cpp
    src/machines/hosts_ii_late.cpp
    src/machines/hosts_iivx.cpp
    src/machines/hosts_lc.cpp
    src/machines/hosts_portable.cpp
    src/machines/hosts_powerbook140.cpp
    src/machines/hosts_powerbook500.cpp
    src/machines/hosts_quadra605.cpp
    src/machines/hosts_quadra700.cpp
    src/machines/hosts_powermac.cpp
    # cpu/m68k
    src/cpu/m68k/m68000.cpp
    src/cpu/m68k/m68000_arith.cpp
    src/cpu/m68k/m68000_bits.cpp
    src/cpu/m68k/m68000_disasm.cpp
    src/cpu/m68k/m68000_flow.cpp
    src/cpu/m68k/m68000_fpu.cpp
    src/cpu/m68k/m68000_fpu040.cpp
    src/cpu/m68k/m68000_fpu_general.cpp
    src/cpu/m68k/fpu_packed.cpp
    src/cpu/m68k/m68000_mc68040.cpp
    src/cpu/m68k/m68000_fast040.cpp
    src/cpu/m68k/idle_passes.cpp
    src/cpu/m68k/m68000_misc.cpp
    src/cpu/m68k/m68000_mmu.cpp
    src/cpu/m68k/m68000_timing20.cpp
    src/cpu/m68k/m68000_timing30.cpp
    src/cpu/m68k/m68000_timing40.cpp
    src/cpu/m68k/mc68030_mmu.cpp
    src/cpu/m68k/mc68851.cpp
    src/cpu/m68k/m68000_pmmu.cpp
    src/cpu/m68k/mc68040_mmu.cpp
    src/cpu/m68k/mc68881.cpp
    # cpu/ppc
    src/cpu/ppc/ppc601.cpp
    src/cpu/ppc/ppc601_branch.cpp
    src/cpu/ppc/ppc601_disasm.cpp
    src/cpu/ppc/ppc601_float.cpp
    src/cpu/ppc/ppc601_idle.cpp
    src/cpu/ppc/ppc601_fast_blocks.cpp
    src/cpu/ppc/ppc601_jit.cpp
    src/cpu/ppc/ppc601_fpu.cpp
    src/cpu/ppc/ppc601_integer.cpp
    src/cpu/ppc/ppc601_loadstore.cpp
    src/cpu/ppc/ppc601_mmu.cpp
    src/cpu/ppc/ppc601_cache.cpp
    src/cpu/ppc/ppc601_timing.cpp
    # cpu/m6502
    src/cpu/m6502/w65c02.cpp
    src/cpu/m6502/w65c02_disasm.cpp
    # cpu/m740
    src/cpu/m740/m740.cpp
    src/cpu/m740/m740_disasm.cpp
    # cpu/m6805
    src/cpu/m6805/m68hc05.cpp
    # cpu/dsp
    src/cpu/dsp/dsp3210.cpp
    # devices/system
    src/devices/system/real_time_clock.cpp
    src/devices/system/via.cpp
    # devices/adb
    src/devices/adb/adb.cpp
    src/devices/adb/adb_wire.cpp
    src/devices/adb/egret.cpp
    src/devices/adb/keyboard.cpp
    src/devices/adb/mouse.cpp
    # devices/power
    src/devices/power/duo_power_manager.cpp
    src/devices/power/m50753.cpp
    # devices/video
    src/devices/video/classic_video.cpp
    src/devices/video/dafb.cpp
    src/devices/video/pangola.cpp
    src/devices/video/wd90c26.cpp
    # devices/floppy
    src/devices/floppy/floppy_drive.cpp
    src/devices/floppy/iwm.cpp
    src/devices/floppy/new_age.cpp
    src/devices/floppy/swim.cpp
    src/devices/floppy/swim3.cpp
    src/devices/floppy/twiggy_drive.cpp
    # devices/scsi
    src/devices/scsi/ncr5380.cpp
    src/devices/scsi/ncr53c96.cpp
    src/devices/scsi/scsi_cable.cpp
    src/devices/scsi/scsi_cdrom.cpp
    src/devices/scsi/prodrive_mechanism.cpp
    src/devices/scsi/scsi_disk.cpp
    # devices/network
    src/devices/network/dp8390.cpp
    src/devices/network/ethernet_cable.cpp
    src/devices/network/host_router.cpp
    src/devices/network/sonic.cpp
    # devices/serial
    src/devices/serial/scc.cpp
    src/devices/serial/nub_host.cpp
    # media
    src/media/cd_disc.cpp
    src/media/disk_image.cpp
    src/media/floppy_media.cpp
    src/media/gcr_disk.cpp
    src/media/gcr_disk_moof.cpp
    src/media/mfm_disk.cpp
    src/media/moof_file.cpp
    src/media/twiggy_disk.cpp
    # hfs
    src/hfs/hfs_decompress.cpp
    src/hfs/hfs_disk.cpp
    src/hfs/hfs_icons.cpp
    src/hfs/hfs_plus_case.cpp
    src/hfs/hfs_script.cpp
    src/hfs/hfs_transfer.cpp
    src/hfs/hfs_volume.cpp
    # text
    src/text/mac_text.cpp
    src/text/mac_text_tables.cpp)
target_include_directories(happymac-core PUBLIC include)
# the ethernet cable between machines is a loopback udp socket
if(WIN32)
    target_link_libraries(happymac-core PUBLIC ws2_32)
endif()

# --- the program ------------------------------------------------------------
find_package(Qt6 6.2 COMPONENTS Widgets REQUIRED)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
add_executable(happymac frontend/main.cpp frontend/resources.qrc)
target_link_libraries(happymac PRIVATE happymac-core Qt6::Widgets)
# the model picker's processor logos are svg; without qt svg they are left out
find_package(Qt6 6.2 COMPONENTS Svg QUIET)
if(TARGET Qt6::Svg)
    target_link_libraries(happymac PRIVATE Qt6::Svg)
    target_compile_definitions(happymac PRIVATE HAPPYMAC_HAVE_SVG)
endif()
target_include_directories(happymac PRIVATE ${CMAKE_SOURCE_DIR}/frontend)
if(WIN32)
    # the loudspeaker and microphone go through the system's wave interface
    target_link_libraries(happymac PRIVATE winmm)
    # a window program; --console attaches a terminal on demand
    target_link_options(happymac PRIVATE -Wl,--subsystem,windows)
else()
    # linux: alsa is opened when the program starts, needing only dlopen
    target_link_libraries(happymac PRIVATE ${CMAKE_DL_LIBS})
endif()

# the moment of compiling, written by a build step so it is never stale
set(HAPPYMAC_BUILD_INFO "${CMAKE_CURRENT_BINARY_DIR}/happymac_build_info.h")
add_custom_target(happymac-build-info
    COMMAND ${CMAKE_COMMAND} -DOUTPUT=${HAPPYMAC_BUILD_INFO}
            -P ${CMAKE_SOURCE_DIR}/cmake/build_timestamp.cmake
    BYPRODUCTS ${HAPPYMAC_BUILD_INFO}
    COMMENT "Stamping build time"
    VERBATIM)
add_dependencies(happymac happymac-build-info)
target_include_directories(happymac PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

# --- the headless runner, a developer's instrument (not built by default) ---
option(HAPPYMAC_RUNNER "build happymac-run, the headless diagnostic runner" OFF)
if(HAPPYMAC_RUNNER)
    add_executable(happymac-run
        tools/run/main.cpp
        tools/run/arena.cpp)
    target_link_libraries(happymac-run PRIVATE happymac-core ${CMAKE_DL_LIBS})
    target_compile_definitions(happymac-run PRIVATE
        HAPPYMAC_ROM_DIR="${CMAKE_SOURCE_DIR}/roms"
        HAPPYMAC_DISK_DIR="${CMAKE_SOURCE_DIR}/disks")
    # --serve replaces operator new here; the runtime must be linked in
    target_link_options(happymac-run PRIVATE -static-libstdc++ -static-libgcc)
    # a snapshot file holds pointers into the program, so it loads where it was built
    if(WIN32)
        target_link_options(happymac-run PRIVATE -Wl,--disable-dynamicbase)
    else()
        target_compile_options(happymac-run PRIVATE -fno-pie)
        target_link_options(happymac-run PRIVATE -no-pie)
    endif()
endif()

# --- a portable folder ------------------------------------------------------
# "cmake --build BUILD --target portable" makes BUILD/HappyMac: the program,
# the libraries it loads, and the notices. Nothing is installed anywhere.
get_filename_component(HAPPYMAC_TOOLCHAIN_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
get_target_property(HAPPYMAC_QT_CORE_LOCATION Qt6::Core IMPORTED_LOCATION_RELEASE)
if(NOT HAPPYMAC_QT_CORE_LOCATION)
    get_target_property(HAPPYMAC_QT_CORE_LOCATION Qt6::Core IMPORTED_LOCATION)
endif()
get_filename_component(HAPPYMAC_QT_LIB_DIR "${HAPPYMAC_QT_CORE_LOCATION}" DIRECTORY)
add_custom_target(portable
    COMMAND ${CMAKE_COMMAND}
            -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
            -DPROGRAM=$<TARGET_FILE:happymac>
            -DOUT=${CMAKE_BINARY_DIR}/HappyMac
            -DQT_LIB_DIR=${HAPPYMAC_QT_LIB_DIR}
            -DTOOLCHAIN_BIN_DIR=${HAPPYMAC_TOOLCHAIN_BIN}
            -P ${CMAKE_SOURCE_DIR}/cmake/portable.cmake
    DEPENDS happymac
    COMMENT "Making the portable folder"
    VERBATIM)
