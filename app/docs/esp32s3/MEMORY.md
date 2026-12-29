# ESP32-S3 Memory Quick Reference

## Memory Usage Example
```
Memory region         Used Size  Region Size  %age Used
           FLASH:     2677716 B   16776960 B     15.96%
     iram0_0_seg:       64560 B     343552 B     18.79%
     dram0_0_seg:      260048 B     327168 B     79.48%
     irom0_0_seg:     1433106 B        32 MB      4.27%
     drom0_0_seg:     2481108 B        32 MB      7.39%
    ext_dram_seg:     8167568 B         8 MB     97.36%
    ext_iram_seg:          0 GB         8 MB      0.00%
    rtc_iram_seg:          0 GB         8 KB      0.00%
    rtc_slow_seg:          0 GB         8 KB      0.00%
        IDT_LIST:          0 GB         8 KB      0.00%
```

## Flash Partition Table (MCUboot)

The 16 MB flash holds two equal image slots for MCUboot (swap using move). The table is
`app/boards/partitions/esp32s3_touch_amoled_1_75_esp32s3_procpu.dtsi`; the application's overlay and MCUboot both include it,
and it replaces the stock `partitions_0x0_amp_16M` table completely (no APP CPU or LP core slots).

| Partition | Offset | Size | Note |
| --- | --- | --- | --- |
| `boot_partition` (MCUboot) | 0x000000 | 64 KB | |
| `sys_partition` | 0x010000 | 64 KB | |
| `slot0_partition` | 0x020000 | 4 MB | the running image; the application is linked to run from here |
| `slot1_partition` | 0x420000 | 4 MB | the update candidate, then the backup |
| `intfs0_partition` (LittleFS) | 0x820000 | 7744 KB | moved from 0x600000 and shrunk from 8 MB |
| `storage_partition` (NVS, BLE bonds) | 0xFB0000 | 192 KB | |
| unused | 0xFE0000 | 124 KB | |
| `coredump_partition` | 0xFFF000 | 4 KB | |

- Every slot starts on a 64 KB boundary, the MMU page of the ESP32.
- The largest signed image is `slot0` minus the swap trailer, `CONFIG_MCUBOOT_UPDATE_FOOTER_SIZE` (0x5000, 20 KB): about
  4076 KB. `scripts/check_image_sizes.py` checks it, and MCUboot's size against `boot_partition`, at the end of every
  sysbuild build.
- The linker does not know the slot: the **FLASH** line of the memory report is still measured against the whole chip
  (16777088 B). The slot limit is enforced after the link, by imgtool (`--max-sectors`, from the signing wrapper) and by
  `scripts/check_image_sizes.py`.
- `ROM_START_OFFSET` is 0x20 (the MCUboot image header, the `mcuboot_hdr` region of the report) and `ROM_END_OFFSET` 0x5096.
- Under MCUboot the application gets less internal data RAM than with simple boot: `dram0_0_seg` is 380672 B instead
  of 399108 B (-18436 B), because `USER_DRAM_END` stops at the bootloader's loader segment.

## Memory Regions

### FLASH (External Flash Chip)
- **What**: Physical storage for your compiled binary
- **Contains**: All sections (irom, drom, iram, dram) before they're loaded
- **Note**: Total FLASH ≠ irom + drom because it also includes code/data that gets copied to IRAM/DRAM at boot

### iram0_0_seg (Instruction RAM - Internal)
- **Size**: ~335 KB
- **Speed**: 2-3× faster than flash
- **Use for**: ISRs, interrupt handlers, time-critical code, WiFi/BT code
- **Place code here**: `void IRAM_ATTR my_function(void) { }`

### dram0_0_seg (Data RAM - Internal)
- **Size**: ~319 KB  
- **Use for**: Stacks, DMA buffers, globals, heap (when no SPIRAM)
- **Critical**: Required for DMA and stack space
- **Place data here**: `DRAM_ATTR uint8_t buffer[1024];`

### irom0_0_seg (Instruction ROM - Virtual/Cached)
- **Size**: 32 MB virtual space
- **What**: Code executes directly from flash via cache (XIP)
- **Speed**: ~70-80% of IRAM with warm cache
- **Use for**: Most application code (default)
- **Default**: Regular functions go here automatically

### drom0_0_seg (Data ROM - Virtual/Cached)  
- **Size**: 32 MB virtual space
- **What**: Read-only data mapped from flash
- **Use for**: Const strings, lookup tables, fonts, images
- **Default**: `const` data goes here automatically

### ext_dram_seg (External SPIRAM)
- **Size**: Up to 32 MB (typically 8 MB)
- **Speed**: 3-4× slower than internal DRAM
- **Use for**: Large buffers, LVGL framebuffers, heap allocations
- **Cannot use for**: stacks, time-critical data, or DMA in general. The one exception is the display: the GDMA reads
  the frame buffers from PSRAM (`CONFIG_MSPI_ESP32_PSRAM_DMA`). Every area's pixels start on a cache line (64 B, the
  data cache's line with `CONFIG_SOC_ESP32S3_DATA_CACHE_LINE_64B`): the buffers start on it (`LV_Z_VDB_ALIGN`), and the
  frame batcher (`EERIE_LEAP_UI_FRAME_FLUSH`) puts each area of a frame in a slot of them that starts on it. The
  driver writes the data cache back per transaction, the GDMA reads external memory in 64-byte blocks, and each
  transaction starts after ESP-IDF's EDMA setup wait. A transaction that the PSRAM could not feed in time (underrun)
  ends early and fails with `-EIO`; the CO5300 driver then sends the whole area again, and an area that still fails
  is redrawn (the batcher invalidates it).
- **Place data here**: `EXT_RAM_BSS_ATTR uint8_t big_buffer[1MB];`

**Important**: SPIRAM shares virtual address space with drom0. Usable SPIRAM = Total - drom0_size (rounded to 64KB pages)

### S3 display memory
- Two RGB565 frames of 434,312 B (466x466x2) live in `.lvgl_buf` in PSRAM. With the frame flush they are the slot
  arrays: every area of a frame renders into its own 64-B-aligned slot of one of them, and the next frame uses the
  other. The 2 MB LVGL pool and the 2.1875 MB SPIRAM heap share PSRAM with the text/rodata copies. The S3 linker
  includes both copies in its overflow check, rounded up to MMU pages.
- Screen construction uses the SPIRAM heap, not the LVGL pool, for widget property tables. An S3 property entry
  holds two `ConfigValue`s and takes 88 B; a slider's 32-entry allocation alone would take 2,816 B of the roughly
  100 KB internal libc arena. The base screens stay resident when an overlay opens, so `UiController` also routes
  plain `new` during overlay construction and mounting through `ScopedNewResource`. Closing and immediately
  reopening an overlay frees the exiting tree before constructing its replacement.
- Transition snapshots are temporary **LVGL pool** allocations. A group switch uses two RGB565 images (868,624 B
  total); a modal overlay uses one RGB565 backdrop (434,312 B), plus an ARGB8888 image only if the overlay needs
  clipping (1,302,936 B total). Capture runs on the renderer stack and leaves at least two simple layer buffers
  in the budget. If the images do not fit, LVGL draws the live views. The compositor blends and swaps directly
  into the current draw area, not into a third frame buffer. Completion, interruption and rebuild release the images.
- The LVGL pointer queue uses 1,920 B of internal RAM (24 reports). The first swipe to a group can span 20 touch
  reports while the renderer finishes a frame, the render work queue builds the group and LVGL takes its snapshots.
  A full queue drops the next report, even if it is the finger lift.
- Code grows the PSRAM in use in steps of 64 KB: the text copy is rounded up to a 64 KB page, rodata starts on the next
  page, and external RAM starts on the page after the rodata. So check both slacks, the text page's and the rodata
  page's (`app/zephyr/zephyr.map`), not only the margin. On 2026-11-10 the production image had 43,712 B of text slack,
  9,532 B of rodata slack and a margin of 114,352 B. On 2026-11-11 the CAN monitor's code no longer fit and the SPIRAM
  heap gave up 64 KB (2.25 MB before): 56,832 B of text slack, 59,980 B of rodata slack and a margin of 48,816 B.
  With Zephyr `475e3623431` the console bench crossed a text page and exceeded PSRAM by 16,720 B.
  `app/bench.conf` enables `EERIE_LEAP_BENCH_COMPACT_LOTTIE` to compile only ThorVG's `tvgLottie*.cpp`
  at `-Os` on the S3. This keeps the same heap as production. The display bench keeps the production `-O2`
  code and already budgets that extra text page by reducing its heap by 64 KiB to 2.125 MiB.
  The optional `-fast-link` profiles group flash text and literals, not IRAM. Compare the maps for both
  layouts before relying on the slack: `_image_irom_size` and `_image_drom_size` round up separately.
  `scripts/check_image_sizes.py` fails the build when the PSRAM runs out, so check its PSRAM line after adding code or
  buffers.
- Keep `LV_DRAW_BUF_ALIGN` at its default: LVGL rounds draw-buffer sizes up to it, a 466x466 RGB565 frame (434,312 B)
  is not a multiple of 64, so the full-screen `lv_draw_buf_reshape()` fails and a later draw writes through NULL. The
  frame batcher also needs it to divide 64 (a build-time check).

### rtc_iram_seg (RTC Fast RAM)
- **Size**: 8 KB
- **Special**: Retains data during deep sleep, executable
- **Use for**: Wake stub code, persistent counters
- **Usage**: `RTC_FAST_ATTR uint32_t wake_count;`

### rtc_slow_seg (RTC Slow RAM)
- **Size**: 8 KB
- **Special**: Retains data during deep sleep, lower power, not executable
- **Use for**: Persistent data, ULP programs
- **Usage**: `RTC_DATA_ATTR uint32_t boot_count;`

## Key Architecture Points

### IRAM/DRAM Share Physical Memory
- Same physical SRAM1 (416 KB), accessed via different buses
- IRAM: Instruction bus (Ibus) at 0x4037xxxx
- DRAM: Data bus (Dbus) at 0x3fcxxxxx
- Linker ensures they don't overlap

### Load (LMA) vs Runtime (VMA) Addresses
- **IRAM/DRAM**: Copied from flash (LMA) to SRAM (VMA) at boot
- **IROM/DROM**: Mapped from flash (LMA) to virtual addresses (VMA) by MMU
- **SPIRAM**: Direct runtime allocation (VMA only)

## Quick Decision Guide

| Need | Use |
|------|-----|
| ISR or critical timing | iram0 (IRAM_ATTR) |
| DMA buffer | dram0 (DRAM_ATTR) |
| Stack space | dram0 (automatic) |
| Regular code | irom0 (default) |
| Const data | drom0 (automatic) |
| Large buffers | ext_dram (malloc or EXT_RAM_BSS_ATTR) |
| Deep sleep data | rtc RAM (RTC_DATA_ATTR) |
