cmake_minimum_required(VERSION 3.25)
set(CMAKE_TOOLCHAIN_FILE ${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm-none-eabi.cmake)
project(openhds C ASM)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# One compiler for releases, CI and the upstream job: Arm GNU Toolchain 15.3.Rel2 (owner, 2026-12-05; Ubuntu's 14.2 gave a
# 1.5 % larger image). -DFREEHDS_ANY_GCC=ON builds with another, for a quick try only.
set(FREEHDS_GCC 15.3.1)
option(FREEHDS_ANY_GCC "Build with an arm-none-eabi-gcc other than Arm GNU ${FREEHDS_GCC}" OFF)
if(NOT CMAKE_C_COMPILER_VERSION VERSION_EQUAL FREEHDS_GCC AND NOT FREEHDS_ANY_GCC)
  message(FATAL_ERROR "arm-none-eabi-gcc ${CMAKE_C_COMPILER_VERSION} (${CMAKE_C_COMPILER}): releases use Arm GNU "
    "Toolchain 15.3.Rel2 (${FREEHDS_GCC}), docs/development.md. Put it first on PATH, or -DFREEHDS_ANY_GCC=ON.")
endif()

# ARM CMSIS 5.9.0 Core headers (Apache-2.0), from ARM's own repository: only the files core_cm4.h needs,
# each pinned by hash (the whole repository is 260 MB). No GigaDevice code: see AGENTS.md.
set(CMSIS_REV 5.9.0)
set(CMSIS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/CMSIS_5-${CMSIS_REV})
set(CMSIS_FILES
  CMSIS/Core/Include/core_cm4.h f5b63d52dd1557b15ca414cb59c264f595a7b5669db2a5878dffe22f4caedc8c
  CMSIS/Core/Include/cmsis_version.h 184c19fd3ee73632edf35a0b4d49cd48be75fbf49e6ccb19d9db05fa83bea4b3
  CMSIS/Core/Include/cmsis_compiler.h b51963d271c1571ca3463654c76aa7ea50c4eac5d0a2710df10414ac64d9e0f8
  CMSIS/Core/Include/cmsis_gcc.h 43bfd1fe69fbbc2ca70aaf7d43cc3e20f16e0c7f66e1bdef9b51af6dc14b2617
  CMSIS/Core/Include/mpu_armv7.h 29206b52ee02290ed6f5a5415ebd4187de802cf176d9b3cb844390d8e5571372
  LICENSE.txt b40930bbcf80744c86c46a12bc9da056641d722716c378f5659b9e555ef833e1)
while(CMSIS_FILES)
  list(POP_FRONT CMSIS_FILES file hash)
  if(NOT EXISTS ${CMSIS_DIR}/${file})
    foreach(wait 2 5 10 0)  # GitHub answers with an error now and then (CI, 2026-12-25)
      file(DOWNLOAD https://raw.githubusercontent.com/ARM-software/CMSIS_5/${CMSIS_REV}/${file} ${CMSIS_DIR}/${file}.part
        STATUS status INACTIVITY_TIMEOUT 30 TLS_VERIFY ON)
      list(GET status 0 failed)
      if(NOT failed)
        file(SHA256 ${CMSIS_DIR}/${file}.part got)
        if(NOT got STREQUAL hash)
          set(failed 1)
          set(status "hash ${got}, expected ${hash}")
        endif()
      endif()
      if(NOT failed)
        file(RENAME ${CMSIS_DIR}/${file}.part ${CMSIS_DIR}/${file})
        break()
      endif()
      file(REMOVE ${CMSIS_DIR}/${file}.part)
      message(STATUS "${file}: download failed (${status})")
      execute_process(COMMAND ${CMAKE_COMMAND} -E sleep ${wait})
    endforeach()
    if(failed)
      message(FATAL_ERROR "${file}: not downloaded in 4 tries; run cmake again later")
    endif()
  endif()
  file(SHA256 ${CMSIS_DIR}/${file} got)
  if(NOT got STREQUAL hash)
    message(FATAL_ERROR "${CMSIS_DIR}/${file}: hash ${got}, expected ${hash}")
  endif()
endwhile()

# The main image's sources. Host-tested ones: see tests/CMakeLists.txt.
set(APP_SOURCES src/startup.c src/lead.c src/boardmap.c src/main.c src/modes.c src/board.c src/fpga.c src/lcd.c src/frame.c src/scheme.c src/ui_time.c src/keys.c src/led.c
  src/analysis.c src/spectrum.c src/math_dsp.c src/math_channel.c src/math_panel.c src/math_pins.c src/math_fft.c src/math_fft_capture.c src/math_fft_ui.c src/math_scpi.c
  src/meter.c src/scope.c src/scope_hw.c src/scope_hw_fh.c src/scope_hw_stock.c src/gen.c src/trigout.c src/sertrig.c src/genwave.c src/genuser.c src/scope_ui.c src/selfcal_ui.c src/scope_keys.c src/keyev.c src/autoset.c src/selfcal.c src/selfcal_hw.c src/selfcal_scpi.c src/gen_ui.c src/battery.c src/power_ui.c src/debug_scpi.c src/fpga_bench.c src/fpga_bench_scpi.c src/handoff.c
  src/powermgr.c src/power_scpi.c src/clock.c src/clock_scpi.c src/settings.c src/settings_record.c src/settings_level.c src/flash.c
  src/flash_policy.c src/slots.c src/loader_update.c src/loader_mgr.c
  src/settings_log.c src/crc32.c src/log.c src/line_rx.c src/uart_scpi.c src/reply_rd.c src/uart_baud.c src/uart_rx.c src/uart_dma.c src/uart_flow.c
  src/dataflash.c src/dataflash_policy.c src/dflash_report.c src/dflash_etest.c  # the data flash's settings ring
  src/zoyi_scpi.c src/wav_calc.c src/shots.c src/shots_scpi.c src/scrpng.c src/png_enc.c  # the Save key's screenshots (PNG) in the data flash
  src/refs.c src/refs_app.c  # reference waveforms R1-R4 in the data flash
  src/mlog.c src/waves.c src/logcsv.c src/logs_app.c  # the meter log and the waveform records (METER.CSV, WAVnnnn.CSV)
  src/spi_hw.c  # SPI0 and its pins
  src/gateware.c src/gateware_scpi.c src/gwinstall.c src/gwstore.c src/stockfat.c src/gwauto.c src/gateware_ui.c src/fpgaflash.c src/spi1_hw.c src/pinmap.c src/gwfault.c src/gwfault_hw.c  # the FPGA's flash, pin mapping and reload
  src/uart_link.c  # USART0's interrupt and pins
  src/textwin.c src/fastmem.c src/hw.c src/usb.c src/scpi.c src/oscfmt.c src/osc_scpi.c src/menu_scpi.c src/sysmenu.c src/wake.c src/cal.c src/model.c src/timebase.c src/vdiv.c src/screenfreq.c src/topbase.c src/sinc.c src/ilv.c src/ctrfilter.c
  src/ui/gfx.c src/ui/language.c src/ui/fonts.c src/ui/fonts_text.c src/ui/widgets.c src/ui/menu.c src/ui/menu_scope.c
  src/ui/scope_screen.c src/ui/meter_screen.c src/ui/gen_screen.c  # UI toolkit, host-tested
  src/meterfmt.c src/meterloop.c src/meterclamp.c src/meteralarm.c src/meter_scpi.c src/gen_scpi.c src/fault.c src/res.c src/beep.c src/meter_ui.c
  src/deepread.c)
# Base LTO group for both builds. Other files have per-object placement
# rules for slow flash, or names consumed by the board and trace tools.
set(DECODE_SOURCES src/decode_scpi.c src/decode/decode.c src/decode/uart.c src/decode/i2c.c src/decode/spi.c src/decode/lin.c src/decode/can.c src/decode/modbus.c src/decode/onewire.c src/decode/mdio.c src/decode/ir.c src/decode/ws2812.c src/decode/dmx.c)
list(APPEND APP_SOURCES ${DECODE_SOURCES})
# widgets.c is shared with the loaders. Apply this flag only to the app.
set_source_files_properties(${DECODE_SOURCES} src/ui/menu.c src/ui/menu_scope.c src/ui/widgets.c
  src/ui/language.c src/ui/scope_screen.c src/keyev.c src/scope_keys.c src/scope_ui.c
  PROPERTIES COMPILE_OPTIONS "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,app>:-flto>")
# U15 command 05 (AC V as frequency) and PB0 as the charger input, both checked on the scope 2026-11-30
# (docs/re/bringup-notes.md section 9); OFF compiles them out
option(METER_FREQ "Build with U15 command 05 (frequency on AC V)" ON)
option(BENCH_U15 "Bench only: trace U15 UART, paired DCV keys and one-shot command 04" OFF)
option(METER_NOTES "Show the meter's SETTLING, FAILED and MISMATCH notes (off: no use to the user)" OFF)
option(BATTERY_PB0 "Build with PB0 read as the charger input" ON)
# A bench-only build (owner, 2026-12-18): :DEBug:FPGA may write B8 (E6) alone, 0 or 1; never released
option(BENCH_E6 "Bench build: let :DEBug:FPGA write B8 alone (gateware-bench.md, E6)" OFF)
# Bench-only: the gateware groups our image may open, OPEN's bits 1-4 (gateware-bench.md stages 3-5); empty = all
set(BENCH_GROUPS "" CACHE STRING "Bench build: OPEN mask of the groups to open, e.g. 0x02 (empty: all)")
# Bench-only rescue: our gateware left locked and unused, so the main image always reaches USB for gateware.py restore
option(BENCH_LOCKED "Bench build: leave our gateware locked, as another map's (gateware-bench.md stage 3)" OFF)
# Bench-only: every cold function and constant past the zero-wait flash, as it will be once that flash is full (development.md "Flash zones")
option(BENCH_COLD_SLOW "Bench build: start .cold at FLASH_ZERO_WAIT_END, for timing" OFF)
# SPI0 (data flash) clock divider: 4 = 30 MHz (default), 8 = 15 MHz, the fallback (src/spi_hw.h)
set(DATAFLASH_SCK_DIV 4 CACHE STRING "SPI0 prescaler of the data flash: 4 (30 MHz) or 8 (15 MHz)")
# Linker scripts are preprocessed with src/layout.h, the one place the flash addresses live
set(UBL "" CACHE STRING "Experimental single-loader profile: ve, vg, at, vc")
option(UBL_SPI1_AB "HDS272S experimental dual Loader slots on FPGA NOR" OFF)
if(UBL_SPI1_AB AND NOT UBL STREQUAL "ve" AND NOT UBL STREQUAL "vc")
  message(FATAL_ERROR "SPI1 A/B requires UBL=ve or vc")
endif()
if(UBL_SPI1_AB)
  add_compile_definitions(UBL_SPI1_AB)
endif()
if(UBL)
  if(UBL STREQUAL "ve")
    set(profile 1)
  elseif(UBL STREQUAL "vg")
    set(profile 2)
  elseif(UBL STREQUAL "vc")
    set(profile 4)
    add_compile_definitions(FREEHDS_AT32F403A)
  elseif(UBL STREQUAL "at")
    set(profile 3)
    add_compile_definitions(FREEHDS_AT32F403A)
  else()
    message(FATAL_ERROR "Unknown UBL profile")
  endif()
  add_compile_definitions(UBL_PROFILE=${profile})
  include_directories(boot/common)
  set(ubl_cpp -DUBL_PROFILE=${profile})
endif()
function(preprocess_ld in out)
  cmake_parse_arguments(P "" "" "DEFS" ${ARGN})
  add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/${out}
    COMMAND ${CMAKE_C_COMPILER} -E -P -x c -DLINKER_SCRIPT ${ubl_cpp} ${P_DEFS} -I${CMAKE_SOURCE_DIR}/src
      ${CMAKE_SOURCE_DIR}/ld/${in} -o ${CMAKE_BINARY_DIR}/${out}
    DEPENDS ${CMAKE_SOURCE_DIR}/ld/${in} ${CMAKE_SOURCE_DIR}/src/layout.h ${CMAKE_SOURCE_DIR}/src/stage0/stage0_board.h VERBATIM)
  add_custom_target(${out}_target DEPENDS ${CMAKE_BINARY_DIR}/${out})
endfunction()

set(LOADER_VERSION "" CACHE STRING "Loader version for this build; empty: layout.h's LOADER_VERSION_DEFAULT")
set(LOADER_DEFS "")
if(LOADER_VERSION)
  set(LOADER_DEFS LOADER_VERSION=${LOADER_VERSION})
endif()
# The USART0 rate of the BLE bridge link (src/uart_baud.h: 460800). 921600 is an experiment: the bridge must be built with the
# same (docs/bridge-ota.md) and tools/check_layout.py then reports the difference from the header's default
set(UART_BAUD "" CACHE STRING "USART0 rate for this build, both images and loaders; empty: uart_baud.h's default")
if(UART_BAUD)
  add_compile_definitions(UART_LINK_BAUD=${UART_BAUD}U)
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
include(cmake/translations.cmake)

# Keep offline builds independent of the full BDF while checking every label.
add_custom_command(OUTPUT hanzi.checked
  COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/ui_hanzi.py --check
  COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/ui_hanzi.py --math --check
  COMMAND ${CMAKE_COMMAND} -E touch hanzi.checked
  DEPENDS tools/ui_hanzi.py src/ui/zh_cn.inc src/ui/hanzi.inc src/ui/math_zh.inc src/ui/math_hanzi.inc VERBATIM)
add_custom_target(check_hanzi DEPENDS hanzi.checked)

# Stage 0 (src/stage0/): the page Owon's bootloader jumps to, never updated; it picks a loader slot. One per board, its
# addresses fixed at compile time (stage0_board.h): stage0.bin (512 KB) and stage0-1mb.bin
function(add_stage0 name)
  preprocess_ld(stage0.ld.in ${name}.ld DEFS ${ARGN})
  add_executable(${name} src/stage0/stage0.c src/slots.c src/crc32.c)
  add_dependencies(${name} ${name}.ld_target)
  target_include_directories(${name} PRIVATE src)
  target_include_directories(${name} SYSTEM PRIVATE ${CMSIS_DIR}/CMSIS/Core/Include)
  target_compile_options(${name} PRIVATE -Wall -Wextra -Werror -ffreestanding ${ARGN})  # CMake's -O3: its bytes are the installed page
  target_link_options(${name} PRIVATE -T${CMAKE_BINARY_DIR}/${name}.ld -Wl,-Map=${name}.map -Wl,--gc-sections
    -nostartfiles -nostdlib)
  set_target_properties(${name} PROPERTIES SUFFIX .elf LINK_DEPENDS ${CMAKE_BINARY_DIR}/${name}.ld)
  add_custom_command(TARGET ${name} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary --gap-fill 0xFF ${name}.elf ${name}.bin
    COMMAND ${CMAKE_SIZE} ${name}.elf)
endfunction()
if(NOT UBL)
add_stage0(stage0)
add_stage0(stage0-1mb -DSTAGE0_1M)
endif()

# The resident loader (src/loader/, docs/loader-and-updates.md), linked once per slot: loader_a.bin, loader_b.bin
function(add_loader name slot)
  if(UBL_SPI1_AB AND LOADER_VERSION GREATER_EQUAL 40)
    set(disk_ld -DBIOS_DISK)
  endif()
  preprocess_ld(loader.ld.in ${name}.ld DEFS ${disk_ld} -DLOADER_SLOT=${slot})
  add_executable(${name} src/loader/loader.c src/loader/update.c src/line_rx.c src/uart_baud.c src/uart_rx.c src/uart_dma.c src/loader/log_stub.c src/startup.c src/boardmap.c src/board.c
    src/hw.c src/keys.c src/usb.c src/usb_desc.c src/scpi.c src/flash.c src/flash_policy.c src/crc32.c src/handoff.c src/lcd.c
    src/fpga.c src/ui/gfx.c src/ui/fonts.c src/ui/widgets.c src/ui/loader_screen.c)
  add_dependencies(${name} ${name}.ld_target)
  target_include_directories(${name} PRIVATE src)
  target_compile_definitions(${name} PRIVATE FLASH_FOR_LOADER LOADER_SLOT=${slot} ${LOADER_DEFS})
  target_include_directories(${name} SYSTEM PRIVATE ${CMSIS_DIR}/CMSIS/Core/Include)
  target_compile_options(${name} PRIVATE -Wall -Wextra -Werror -fstack-usage -Os)  # since V18: 34.5 -> 23.9 KB
  target_link_options(${name} PRIVATE -T${CMAKE_BINARY_DIR}/${name}.ld -Wl,-Map=${name}.map
    -Wl,--gc-sections -nostartfiles --specs=nano.specs --specs=nosys.specs)
  set_target_properties(${name} PROPERTIES SUFFIX .elf LINK_DEPENDS ${CMAKE_BINARY_DIR}/${name}.ld)
  add_custom_command(TARGET ${name} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary -R .disk ${name}.elf ${name}.bin
    COMMAND ${CMAKE_SIZE} ${name}.elf)
endfunction()
if(NOT UBL)
add_loader(loader_a 0)
add_loader(loader_b 1)

# The main image carries both links, to write the slot stage 0 is not using (src/loader_mgr.c)
add_custom_command(OUTPUT loader_blobs.c
  COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/mkslots.py loader_a.bin loader_b.bin loader_blobs.c
  DEPENDS loader_a loader_b ${CMAKE_SOURCE_DIR}/tools/mkslots.py ${CMAKE_SOURCE_DIR}/tools/oslayout.py)
add_custom_target(loader_blobs DEPENDS ${CMAKE_BINARY_DIR}/loader_blobs.c)
set_source_files_properties(${CMAKE_BINARY_DIR}/loader_blobs.c PROPERTIES GENERATED TRUE)
else()
  include(boot/ubl.cmake)
endif()


# One image from APP_SOURCES: NAME, its linker script and what is defined for it
function(add_app name)
  cmake_parse_arguments(A "COMPOSITE" "" "EXTRA_SOURCES;DEFS" ${ARGN})
  set(sources ${APP_SOURCES})
  if(A_COMPOSITE)  # the vendor interface, a read-only drive and a serial port (usb_comp.c) instead of usb.c, which the loaders keep
    list(REMOVE_ITEM sources src/usb.c)
    list(APPEND sources src/usb_comp.c src/usb_desc.c src/msc.c src/vfat.c src/usb_files.c src/usb_info.c src/scpi_chan.c)
  endif()
  if(UBL)
    list(REMOVE_ITEM sources src/loader_mgr.c src/loader_update.c src/slots.c src/flash.c src/flash_policy.c)
    add_executable(${name} ${sources} ${A_EXTRA_SOURCES} boot/app.c)
    add_dependencies(${name} check_hanzi)
  else()
  add_executable(${name} ${sources} ${A_EXTRA_SOURCES} ${CMAKE_BINARY_DIR}/loader_blobs.c)
  add_dependencies(${name} loader_blobs check_hanzi)
  endif()
  target_compile_definitions(${name} PRIVATE FLASH_FOR_APP ${A_DEFS})  # flash.c: one loader slot (dataflash.c: dataflash_policy.c)
  if(BOOT_MODE)  # the first screen: MODE_SCOPE (default), MODE_METER or MODE_GEN
    target_compile_definitions(${name} PRIVATE BOOT_MODE=${BOOT_MODE})
  endif()
  if(A_COMPOSITE)
    target_compile_definitions(${name} PRIVATE USB_COMPOSITE)
  endif()
  target_compile_definitions(${name} PRIVATE SCPI_MAX_TABLES=21)  # 12 on the loaders (their code is unchanged)
  if(NOT DATAFLASH_SCK_DIV EQUAL 4)
    target_compile_definitions(${name} PRIVATE SPI_HW_PRESCALER=${DATAFLASH_SCK_DIV}U)
  endif()
  if(NOT METER_FREQ)
    target_compile_definitions(${name} PRIVATE METER_FREQ_ENABLE=0)
  endif()
  if(BENCH_U15)
    target_compile_definitions(${name} PRIVATE BENCH_U15=1)
  endif()
  if(METER_NOTES)
    target_compile_definitions(${name} PRIVATE METER_NOTES=1)
  endif()
  if(BENCH_E6)
    target_compile_definitions(${name} PRIVATE BENCH_E6=1)
  endif()
  if(NOT BENCH_GROUPS STREQUAL "")
    math(EXPR groups "${BENCH_GROUPS} & 0x1E" OUTPUT_FORMAT HEXADECIMAL)
    string(REGEX REPLACE "^0x" "" gtag "${groups}")
    target_compile_definitions(${name} PRIVATE BENCH_GROUPS=${groups} BENCH_GROUPS_TAG="${gtag}")
  endif()
  if(BENCH_LOCKED)
    target_compile_definitions(${name} PRIVATE BENCH_LOCKED=1)
  endif()
  if(NOT BATTERY_PB0)
    target_compile_definitions(${name} PRIVATE BATTERY_PB0_ENABLE=0)
  endif()
  if(BENCH_COLD_SLOW)
    target_compile_definitions(${name} PRIVATE BENCH_COLD_SLOW=1)
    set(ld_defs DEFS -DBENCH_COLD_SLOW)
  endif()
  preprocess_ld(app.ld.in ${name}.ld ${ld_defs})
  add_dependencies(${name} ${name}.ld_target)
  target_include_directories(${name} PRIVATE src)
  target_compile_options(${name} PRIVATE -fstack-usage)  # .su files beside the objects, for the stack check
  target_include_directories(${name} SYSTEM PRIVATE ${CMSIS_DIR}/CMSIS/Core/Include)
  target_compile_options(${name} PRIVATE -Wall -Wextra -Werror -Wdouble-promotion)
  # Every file -Os (CMake's own -O3 comes first; docs/development.md "Build"): -O2 only for a measured miss
  target_compile_options(${name} PRIVATE -Os)
  # 3.5 KB smaller with the pinned compiler (docs/development.md "Build"); not the loaders. Not -fno-move-loop-invariants:
  # it put a load into lcd_frame_rows's loop, frames 3 to 6 % slower on an HDS242S
  target_compile_options(${name} PRIVATE -fno-reorder-blocks -fno-jump-tables -fno-schedule-insns2
    -fno-optimize-sibling-calls -fno-tree-tail-merge -fno-if-conversion
    -fno-inline-small-functions -fipa-pta)
  target_link_options(${name} PRIVATE -flto=1 -Os -fstack-usage
    -T${CMAKE_BINARY_DIR}/${name}.ld -Wl,-Map=${name}.map -Wl,--gc-sections
    -nostartfiles --specs=nano.specs --specs=nosys.specs)
  set_target_properties(${name} PROPERTIES SUFFIX .elf LINK_DEPENDS ${CMAKE_BINARY_DIR}/${name}.ld)
  add_custom_command(TARGET ${name} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary ${name}.elf ${name}.bin
    COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/check_cold_rodata.py ${name}.map
    COMMAND ${CMAKE_SIZE} ${name}.elf)
endfunction()
# Our own memset (newlib-nano's is a byte loop): not to be turned back into a call to itself
set_source_files_properties(src/fastmem.c PROPERTIES COMPILE_OPTIONS "-ffreestanding;-fno-tree-loop-distribute-patterns")

option(EXTERNAL_FONTS "Load Chinese and meter artwork from SPI0" ON)
include(cmake/features.cmake)
add_app(app COMPOSITE EXTRA_SOURCES src/wave_disk.c)
target_compile_definitions(app PRIVATE WAVE_DISK LONG_AWG)
target_compile_definitions(app PRIVATE ${app_feature_defs})
if(EXTERNAL_FONTS)
  file(CONFIGURE OUTPUT fontpack.options CONTENT "@fontpack_args@" @ONLY)
  add_custom_command(OUTPUT font_layout.h ui-font.bin
    COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/fontpack.py ${CMAKE_BINARY_DIR} ${fontpack_args}
    DEPENDS fontpack.options tools/fontpack.py tools/translation_pool.py src/ui/zh_cn.inc src/ui/hanzi.inc src/ui/fonts.c VERBATIM)
  target_sources(app PRIVATE src/fontstore.c ${CMAKE_BINARY_DIR}/font_layout.h)
  target_include_directories(app PRIVATE ${CMAKE_BINARY_DIR})
  target_compile_definitions(app PRIVATE EXTERNAL_FONTS)
  # Only objects without cold placement or entry point constraints.
  set_property(SOURCE
    src/modes.c src/board.c src/fpga.c src/frame.c src/scheme.c src/ui_time.c src/keys.c src/led.c
    src/scope.c src/scope_hw.c src/genuser.c src/power_ui.c src/handoff.c src/clock.c src/flash.c
    src/flash_policy.c src/crc32.c src/log.c src/line_rx.c src/uart_scpi.c src/reply_rd.c
    src/uart_baud.c src/uart_rx.c src/uart_dma.c src/uart_flow.c src/dataflash.c src/zoyi_scpi.c
    src/wav_calc.c src/scrpng.c src/png_enc.c src/mlog.c src/waves.c src/logcsv.c src/logs_app.c
    src/spi_hw.c src/pinmap.c src/gwfault_hw.c src/uart_link.c src/textwin.c src/hw.c src/scpi.c
    src/oscfmt.c src/osc_scpi.c src/wake.c src/cal.c src/timebase.c src/vdiv.c src/screenfreq.c
    src/topbase.c src/ilv.c src/ctrfilter.c src/res.c src/beep.c src/deepread.c src/usb_comp.c
    src/usb_desc.c src/msc.c src/vfat.c src/usb_files.c src/scpi_chan.c src/fontstore.c
    APPEND PROPERTY COMPILE_OPTIONS "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,app>:-flto>")
  file(GLOB log_inputs CONFIGURE_DEPENDS src/*.c)
  foreach(input IN LISTS log_inputs)
    get_filename_component(module ${input} NAME_WE)
    if(NOT module MATCHES "^(log|gateware)$")
      set_property(SOURCE ${input} APPEND PROPERTY COMPILE_DEFINITIONS
        "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,app>:LOG_MODULE=${module}>")
    endif()
  endforeach()
  add_custom_command(OUTPUT log_ids.h log_ids.json
    COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/log_ids.py ${CMAKE_BINARY_DIR}
    DEPENDS tools/log_ids.py ${log_inputs} VERBATIM)
  target_sources(app PRIVATE ${CMAKE_BINARY_DIR}/log_ids.h)
endif()

# The first install's image for each board; mkinstall.py checks app.bin's lead page and tags on the way
if(NOT UBL)
add_custom_command(OUTPUT install.bin install-1mb.bin
  COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/mkinstall.py stage0.bin loader_a.bin loader_b.bin app.bin
    install.bin
  COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/mkinstall.py stage0-1mb.bin loader_a.bin loader_b.bin app.bin
    install-1mb.bin
  DEPENDS stage0 stage0-1mb loader_a loader_b app ${CMAKE_SOURCE_DIR}/tools/mkinstall.py ${CMAKE_SOURCE_DIR}/tools/oslayout.py)
add_custom_target(install_image ALL DEPENDS install.bin install-1mb.bin)
else()
  add_custom_target(ubl_images ALL COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/boot/package.py ${profile} $<BOOL:${UBL_SPI1_AB}>
    DEPENDS app loader stage0 VERBATIM)
endif()
