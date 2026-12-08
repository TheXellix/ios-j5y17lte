# j5y17lte (SM-J530F, Exynos7870) port log

Base: ios-a5xelte (SM-A510F, Exynos7580). Device: SM-J530F rev07, bootloader
J530FXXS9CUE5, unlocked, TWRP recovery. Full partition backup kept off Git.

## Hardware map (from the phone's own rev07 DTB, BOOT DTBH entry 5)

| Item | J5 (7870) | A5 (7580) |
| --- | --- | --- |
| GIC-400 | GICD 0x104e1000, GICC 0x104e2000 | 0x10c01000 / 0x10c02000 |
| Timer | 26 MHz, CNTFRQ_EL0 reads 0 | same |
| eMMC | dw_mmc 0x13540000, SPI 245 | same |
| Bootloader FB | 0x67000000, 720x1280, 32 bpp, stride 2880 | 0x67000000, 1080x1920 |
| DECON / DSIM | 0x14830000 / 0x14800000 | same |
| PMU (reboot) | 0x10480000; INFORM2 +0x808, INFORM3 +0x80c, SWRESET +0x400 | 0x10460000 |
| Watchdog | 0x10170000 | 0x101b0000 |
| last_kmsg ring | exynos-snapshot log_kernel 0x46800000, 2 MiB | same |
| Touch | Imagis IST3038H, I2C 0x50 | Zinitix |
| PMIC | S2MPU05 | S2MPU03 |
| RAM | 0x40000000-0x7e3fffff, 0x80000000-0xbfffffff | |

0x104e0000 is the GIC on the J5 but a pin bank on the A5: A5 touch/keys/GPU
code must stay disabled (a5touch=0 a5touchprobe=0 a5keys=0, no a5gpu).

## Device results

- 2026-11-14 probe4k (J5XNU001), BOOT p10 only, readback hash matched.
  Phone returned to TWRP by itself. last_kmsg marker: CurrentEL 0x4, SCTLR
  0x30c5183c (MMU off), FDT 0x48000000 (magic ok), image at 0x40080000
  (S-Boot copies the kernel there, unlike the A5's 0x40205000), MPIDR
  0x80000000, MMFR0 0x1122 (4K yes, 16K no), CNTFRQ 0, result 4: 4 KiB MMU
  on, TCR 0x80a03520, SCTLR 0x30c5183d.
- 2026-11-14 first XNU boot attempt with the payload in the ramdisk slot
  (25 MB): S-Boot loops with "could not do normal boot, invalid ramdisk
  length". TWRP's 13.5 MB ramdisk is accepted. Recovered via download mode
  and Heimdall.
- 2026-11-14 payload appended to the loader in the kernel slot (16.7 MB,
  J5EMBED header at +64 KiB), stock 1.1 MB ramdisk, CI kernel run 43588711096
  (patches-j5 0001 + 0002), root rd=emmcroot0 emmcroot=USERDATA on the iOS
  16.7.16 iPhone 8 Plus HFSX root (USERDATA verified in 64 MiB chunks).
  Flashed with Heimdall. User reports XNU verbose console text scrolling
  slowly on the panel: the S-Boot DECON scanout of 0x67000000 shows XNU's
  framebuffer console without any panel re-initialisation.
- 2026-11-14 boot 1 log (TWRP last_kmsg, 673 KB, a few DRAM bit flips after
  the key reset): XNU 22.6.0 boots on 1 CPU, GICv2 mapped from the ADT,
  A5XELTE eMMC finds GPT USERDATA (first LBA 5558272), hfs mounts
  J5IOSROOT, launchd runs all boot tasks, "Early boot complete. Continuing
  system boot", backboardd and SpringBoard exec, backboardd opens the
  AppleCLCD and creates surfaces. 14 eMMC CMD17 errors (RINTSTS 0x424/0x42c:
  HTO data starvation) cause page-in failures -> SIGBUS (code 0xa) in
  SpringBoard x2, callservicesd x2, xpcproxy, chronod, ... AppleCLCD still
  used the A5's fixed 1080x1920 geometry; perf lines every 5 s flood the
  console (use a5fb_perf=0).
- patch j5 0003: CMD17 retry (up to 8, FIFO reset each attempt) and a
  1080x1920 iPhone 8 Plus canvas at 0x68000000 scaled 2/3 into the panel.
- 2026-11-14 boot 3 (kernel run 4, cpus=4, console not muted): 4/4 CPUs
  initialized, SGI1 verified. No eMMC CMD17 errors. backboardd presents 19
  frames of the 1080x1920 surface; SpringBoard creates its own surfaces
  (272x184, 360x246); PosterBoard crashes once (SIGTRAP), driverkitd once.
  Userland reaches maild, bluetoothd, searchd, fairplayd. backboardd turns
  the display off when idle (no touch input) -> use a5fb_keep_on=1. disp0
  canvas changed to 1080x1920 (backboardd also created 720x1280 surfaces).
- boot 4: kernel run 5 (patch j5 0004: RAM log continues while the panel
  console is muted), cpus=4, a5fb_noconsole=1, a5fb_keep_on=1.
- 2026-11-14 boot 5 (kernel run 6, patches j5 0005 + 0006): iOS home screen
  reached (status bar, dock, two "Waiting..." placeholder icons). All four
  GPIO keys work (Home unlocks). Touch: S2MPU05 ID 0x2, LDO34 0x3c -> 0xfc
  (tsp_avdd was off after S-Boot); IST3038H acks 0x50 but reads fail
  (IICSTAT stuck 0xb0 / NACK 0x11) -> patch j5 0007 follows the Linux
  s3c2410 START / repeated START / STOP sequences.
- 2026-11-14 boot 6 (patch j5 0007): I2C reads now succeed; HIB_INTR_MSG
  returns 0x8ead8ead (firmware not scanning). Patch j5 0008 sends the Linux
  ist30xx_start() commands (MODE_SPECIAL 0, FW_START 1) to HIB_CMD
  0xb00b013c and ignores the idle value.
- 2026-11-14 boot 7 (patch j5 0008): start commands acked, firmware stays at
  0x8ead8ead (IST30XX_INITIAL_VALUE, "end initial") with HIB_TOUCH_STATUS 0.
  tools/j5-isttool (raw I2C from TWRP over /dev/i2c-11) shows the working
  Linux state: status 0x....0075 with a running frame counter in [31:20],
  INTR_MSG 0x08000800. Linux resume sends MODE_SPECIAL with
  NOISE_MODE_POWER (bit 8); patch j5 0009 does the same and power-cycles
  LDO34 (ist30xx_reset timing) if the firmware stays idle.
- boot 8 (patch j5 0009): still idle after the POWER mode bit and an LDO34
  power cycle. Patch j5 0010 sets GPA0-6 (touch INT) to input before power-on.
- boot 9 (patch j5 0010; GPA0-6 was already input, con=0): chip id 0x38d;
  ~600 ms after MODE_SPECIAL(POWER) + FW_START the HIB_TOUCH_STATUS frame
  counter runs (0x02200075, 0x04600075), as under Linux. 0x8ead8ead only
  means no message since boot; the 0009 idle reset was wrong. Patch j5 0011
  resets only when the status frame counter stops.
- boot 10 (kernel run 10): user touched corners and swiped, no events: the
  driver required (msg & 0xc00) == 0xc00 like the 30xxc header. Live capture
  under Linux with j5-isttool: touch messages are 0x..001801 (count 1,
  finger 1, bit 11 only, top byte varies), release 0x08000800; coordinates
  0x11xxxyyy (id [31:28], x [23:12], y [11:0]) in 720x1280 panel pixels.
  Patch j5 0012 accepts bit-11 messages.
- 2026-11-15 boot 11 (patch j5 0012): touch works (taps, swipes, slide to
  power off). SpringBoard SIGTRAP after opening/closing the notification
  centre, preceded by a 3.1 s "Completed Runloop Hang"; iOS sees the display
  as 360x640@3x (1080x1920), not a real iPhone geometry.
- patch j5 0013: canvas size from /j5-panel canvas-width/height, each
  presented layer scaled straight into the panel (no uncached canvas pass),
  HID and touch target size from the ADT. tools/mkadt_j5y17lte.py --model
  iphone8 selects iPhone10,4 / D201AP, display-scale 2, 750x1334.
- 2026-11-15 boot 12/13 (iPhone 8 root, 750x1334): first boot stuck on the
  Apple logo; second boot (kernel run 14) reaches the UI in ~9 min.
  Mali-T830: S-Boot leaves pd-g3d on (status 0x3000f) and the G3D clocks
  enabled; GPU_ID 0x08300010 (T830 r0p1), one shader core, one L2, one
  tiler. eMMC: busy ~29.7 s of every 30 s at ~4.5 MB/s single-sector PIO,
  2.2 GB read in ~9 min (re-reads under a 512 MiB RAM window).
- boot 14: RAM window 736 MiB (loader RAM_MIB=736, ADT dram-size,
  ends 0xae000000 below mfc_nfw) and a5emmc_blocks=32.
- boot 14 (736 MiB, a5emmc_blocks=32): UI in ~3 min (was ~9); eMMC 13.7 MB/s
  busy (was 4.5), max request 27 ms (was 407), no errors.
- patch j5 0015: A5XELTEGPU accepts the J5 Mali-T830 (pd-g3d/CMU_G3D gates,
  inherited clock, SC_LS_ALLOW_ATTR_TYPES quirk); ADT gpu nub; tools/j5-boot.sh.
- 2026-11-15 boot 15 (patch j5 0015, a5gpu=3): first Mali-T830 job. L2,
  shader and tiler power on (ready=1 each, T830 shader config 0x10000 read
  back), the private WRITE_VALUE job completes through AS0 in 65 us with
  header DONE, no MMU/GPU fault and both readback words correct.
- patch j5 0016: scanout clear test (a5gpu=5) at the J5 panel centre.
- boot 16 (patch j5 0016, a5gpu=5): the fragment clear fails with JS status
  0x58 DATA_INVALID_FAULT (job IRQ fail bit 16): the A5 fixture builds a T720
  SFBD (Panfrost arch v4); the T830 is arch v5 and needs an MFBD.
- patch j5 0017: T830 MFBD fixture (Mesa genxml v5: local storage, parameters,
  disabled tiler context, RGB render target 0; framebuffer pointer bit 0).
- boot 17 (patch 0017, a5gpu=4): still DATA_INVALID_FAULT 0x58. Mesa pan_props:
  T820/T830 have no_hierarchical_tiling like the T720. Patch j5 0018: disabled
  tiler with USER mask 4095, 516-byte list, body magic 0xa0000000.
- boot 18 (patch 0018, a5gpu=4): the T830 MFBD fragment job completes (JOB_IRQ
  done, header DONE, no MMU/GPU fault), but 0/256 pixels match. Patch j5 0019:
  RT clean pixel write enable (clear-only frame) and a readback log.
- 2026-11-15 boot 19 (patch j5 0019, a5gpu=4): first T830 render. The MFBD
  fragment clear writes 256/256 red pixels (readback ff0000ff), job DONE in
  92 us, no faults.
- boot 20 (a5gpu=5): scanout clear job completes (1.35 ms). boot 21 (a5gpu=6):
  fence 1 256/256, fence 2 0x58: the reuse writes the clear colour at the SFBD
  offset fb[32], which is the MFBD RT format word; fixed in patch j5 0020.
- patch j5 0020: second fence clear colour at the MFBD RT clear words; T830
  texture self-test (a5gpu=7): Mesa-generated v5 fixture (tools/j5-gpu), MFBD
  with the tiler active, GPU model flag from GPU_ID.
- 2026-11-15 boot 22 (patch j5 0020, a5gpu=7): first T830 shader. Tiler job (slot
  1) DONE in 0.2 ms, fragment job (slot 0) DONE in 0.15 ms; the Mesa-compiled
  Midgard copy shader sampled the red texture over a black clear: 256/256.
- boot 23 (a5gpu=6): both fenced clears complete, red then green, 256/256 each.
  All A5 private GPU stages 3-7 now pass on the J5 Mali-T830. Next: the iOS
  Metal path (a5mali-metal plugin, on-device shader compiler, native queue)
  still emits T720 v4 descriptors and must move to v5.
- 2026-11-15 boot 24 (run20 kernel, cpus=8): same panic as the A5 —
  "Ticket lock 0xfffffff007b8c880 is unexpectedly owned" (pset0 + 0x100,
  the pset0 scheduler lock) on CPU 1 while CPU 2 came online, with two SMP
  psets (cluster 1 = MPIDR 0x10x). Patch 0022 merges both A53 clusters into
  logical cluster 0, as the Sweet port does (j5clusters=2 restores two).
- S2MU005 read from TWRP (i2c-12 0x3b, i2c-9 0x3d): RVBAT 0x89a2 = 4301 mV,
  RSOC 0x3e37 = 97.2 % raw (100 % UI, capacity_max 950), RCUR_CC 0x007f =
  -31 mA, CHG_STATUS0 0xa0 (VBUS ok, idle/full). Patch 0021 feeds these to
  SweetBattery (IOPMPowerSource, 3000 mAh).
- CPU DVFS table of this chip, measured in TWRP (BUCK1 is shared by both
  clusters): 546 MHz 625.0 mV, 676 668.75, 757 693.75, 839 712.5,
  902 737.5, 1014 781.25, 1144 825.0, 1248 868.75, 1352 906.25,
  1482 956.25, 1586 1006.25 mV. S2MPU05 BUCK1: CTRL1 0x1a, OUT 0x1b,
  V = 400 mV + 6.25 mV * code.
- 2026-11-15 boot 25 (run21, cpus=8): **all 8 CPUs online** (one logical
  cluster), SpringBoard up, battery correct on screen (user). J5 CLOCK:
  both CPUCL PLLs 0xa15b0501 = 902.2 MHz (P5 M347 S1), dividers 0, but the
  PMU cycle counter measured only 302 MHz. Patch 0024 adds a calibrated
  spin-loop check (2 cycles/iteration: 449.8 M it/s at 902 MHz, 791.2 M
  at 1586 MHz in TWRP) and j5cpufreq=MHz DVFS (BUCK1 + PLL, ECT values:
  1586 = P3 M183 S0, same bus dividers as 902).
- 2026-11-15 boot 26 (run23: 8 CPUs, j5cpufreq=1586, a5gpu=8 a5fb_gpu=1):
  DVFS works: BUCK1 raised, both PLLs 0xa15b0501 -> 0xa0b70300 (1586 MHz),
  locked in 1 us; the spin loop went 601 -> 1057 (x1.76 = 1586/902). User:
  "molto più fluido". The PMU cycle counter readings are not usable.
  T830 texture fixture 256/256 and the private runtime queue is ready, but
  the full-frame GPU present silently fell back to the CPU: patch 0025
  logs the reason. j5-boot.sh now defaults to cpus=8 j5cpufreq=1586.
- 2026-11-15 boot 27 (run24): display off/on now blanks the AMOLED panel
  (user: works). GPU present: every full-screen swap passes the gate but
  the runtime queue was refused — a5g3d_queue_acquire checked the A5's
  G3D power/clock registers (PMU +0x64, CMU 0x800/0x900). Patch 0027 uses
  the J5 ones (pd-g3d +0x4, CMU_G3D 0x804/0x808).
- 2026-11-15 boot 28 (run25, patch 0027): **first iOS frames scaled and
  presented by the Mali-T830** ("A5XELTE G3D: full-frame source=3 fences
  3/4 shown=1"), no fallback, fault or DMA-uncertain lines. User: image
  correct, very fluid, ~10-12 FPS by eye (the CoreAnimation software
  renderer is now the limit), boot still ~3 min. Metal is not available
  to iOS (no IOAcceleratorES / Metal device on the T830 yet).
- 2026-11-15 boot 29 (run26, patch 0028, a5gpuclient=1 a5metal=1, no
  provider installed yet): boots to the home screen; the opt-in stock Metal
  discovery proxy (IOAcceleratorES) registers; the GPU present keeps
  running (shown=256 by the end). Userland: metal2vulkan, spirv-val and the
  Mesa Midgard backend build for iOS in CI; the five runtime encoders are
  ported to v5 and compile; provider bundle + compiler package in progress.
- 2026-11-22 boot 30 (run26, A5MaliMetal provider + a5shader-compile
  installed): "A5XELTE Metal: resource client authorized" for backboardd,
  which creates its first surfaces and then waits; SpringBoard never gets
  a frame (user: stuck, console shows "exec a5shader-compile" repeating).
  Cause: a5Serve exits when generic602-606.json (A5 private captures) are
  missing, launchd KeepAlive respawns it, and backboardd's only request
  (fragment downsample_4_frag_lph, no constants) is never served. QuartzCore
  default.metallib sha256 11c74cc4... is the same library the A5 recipes
  were built for. Fix: recipes optional, a profile 603 scaffold generated
  on the PC from the image's metallib (j5-make-scaffold603.py), compiler
  stderr kept in /private/var/log/a5shader-compile.log.
- 2026-11-23 boots 31-38: compiler service runs (companions.json pairs
  each stage with an interface-matched companion, generated from the
  phone's metallib); downsample_4/8, downsample_blur_vert, attachment_clear
  compile on the phone to Midgard. Provider: empty compiled registry
  enables the native backend; new position+one-UV vertex shape; inactive
  QuartzCore RT1 accepted (descriptor, encoder gate, attachment state).
  Native jobs need boot-arg a5native=1 (lab switch): cycle 38 accepted the
  first dynamic pipelines, then path_blit_vert_lph failed in metal2vulkan
  (companion wrote RT0-2; companions now RT0-only, not yet tested).
  Unattended loop: j5twrp=SECONDS (patch 0029) reboots into TWRP,
  patched OrangeFox skips the system_readonly prompt (backup in
  backup/recovery), /usr/local/sbin/j5-root-install via sudoers,
  tools/j5-cycle.sh; CI on macos-15-intel when arm64 has no capacity.
- 2026-11-24 cycles 39-44 (unattended): soft fallback (placeholder
  functions, no-op pipelines, skipped draws) keeps backboardd alive; first
  iOS native GPU jobs on the T830 complete (status=0, no MMU faults); lock
  screen clock/date drawn through Metal, unlock works but very slow (first
  compiles of each shader on the A53 block CoreAnimation). Provider log now
  in /private/var/tmp/a5mali-backboardd.log. Linked: fixed_vert/frag (main
  QC shader), downsample_4/8, narrow_blur_7, single_pass_blur_3,
  std_vert1+home_affordance (colour-first vertex). Missing: narrow_blur_11..27
  (Midgard code 16-38 KiB and TLS 16-160 B exceed the dynamic limits of 16 KiB
  / no TLS), path_blit (storage buffer + instancing), wallpaper (PosterBoard
  crashes outside Metal). metal2vulkan builds and runs on the Linux host
  (src/m2v). Next: bigger code + TLS in the emitter, parallel compiler
  workers, precompile collected requests on the PC, batched GPU submission.
- 2026-11-25 cycles 45-49: parallel compile workers (3); large blurs
  (Midgard fragments to 44 KiB in HUGE_FS_CODE, TLS buffer for spills)
  compile and link; all native jobs complete without faults. Timing:
  command buffers 60-220 ms, almost all GPU time. S-Boot leaves the G3D at
  343 MHz (MIF already 902 MHz, MEM_PLL 1804): GPU DVFS (patch 0030,
  j5gpufreq, default 728 MHz, BUCK2 already 775 mV) halves job times
  (full-screen draw 40 -> 19 ms, small 6 -> 3.4, clear 3.5 -> 1.9).
  Native MFBD preload (instead of the textured preload TILER job per draw)
  faulted with TILE_RANGE_FAULT on its first draw: opt-in only. Batching
  is bounded by the AS1 design (4 surface + 4 buffer windows per batch).
- 2026-11-26 shader precompilation on the PC: each install+flash had
  replaced the phone's root (and its compiled stages) with the PC image.
  tools/j5-cycle.sh now harvests every shader request into
  work/precomp/store; j5-precompile.py (line-for-line port of the dynamic
  stage path) with metal2vulkan and a host-built midgard-generic602
  produces publications byte-identical to the phone's (18/18 stages and
  the path_blit failure receipt), all 35 in ~1.5 s; j5-install-metal.sh
  puts them in the image. Cycle 52: 0 stages compiled on the phone; the
  only wait left (65 s, path_blit failure) is now precompiled too.
- 2026-11-27 cycles 55-62: every frame draws (0 failed command buffers).
  Fixed: dynamic pipeline names were autoreleased UTF8String buffers (the
  emitter then refused every draw of the pipeline at commit, "vertex span
  zero"); inactive RGBA16Float RT1; RAW64 RT0 store of RGBA16F blend
  variants in the dynamic ABI; one read-only texture bound to two slots.
  Control Center, Spotlight, notifications and their blur render.
- 2026-11-28 speed (cycles 63-66, per-batch wall-time log with draw labels):
  the GPU is not slow per job; each draw paid preload + writeback over its
  whole scissor (usually the full screen). xnu patch 0032 + plugin hint
  (A5NativeBoundsCapability): after the vertex job the kernel reads the
  screen-space positions and shrinks the fragment job to the covered tiles
  (median full-scissor draw 21.3 -> 7.3 ms). The shader-emulated anisotropic
  filtering tripled CoreAnimation fixed_frag code (6672 -> 2128 bytes,
  11 -> 6 regs); now isotropic by default (A5_SHADER_ANISOTROPY=1 restores),
  all fragment code 406 -> 160 KiB. Open: full-screen draws with the
  256x1 RGBA16F LUT + 32x32 texture still take ~184 ms; a full-screen clear
  takes ~8 ms (~150 Mpixel/s) at 728 MHz / MIF 902 MHz: needs a controlled
  GPU benchmark or performance counters. Next: draw merging per render
  pass (one preload/writeback), variable_blur (SAMPLED_IMAGE lowering),
  wallpaper (PosterBoard).

### 2026-11-28 — GPU clear micro-benchmark (metal30, kernel run33)
- BGRA8 clears, kernel batch time (submit→done): 64² 1.3 ms, 512² 1.75 ms, 750×1334 2.9 ms, 1024² 3.3 ms
  → ~1.3 ms fixed per batch + ~1.9 ms/Mpix (~530 Mpix/s, ~2.1 GB/s; close to T830 MP1 1 px/clk @728 MHz).
  Wall time per commit+wait is ~2.2 ms above the batch time (userland overhead).
- Fill rate/memory is NOT the bottleneck; the 184 ms full-screen LUT draws are shader-bound. The per-commit
  fixed cost (~3.5 ms) dominates small draws.
- L2_MMU_CONFIG (0xf0c) reads 0 on this GPU; j5l2mmufix=1 changes nothing (identical numbers).
- BUG: a clear-only pass on an RGBA16Float (f115) target faults the fragment job (js_status 0x58
  DATA_INVALID_FAULT) → storage quarantined, every later commit fails e00002d8 until reboot.
- Fixed (metal32): RGBA16Float clears. Two Mesa v5 discrepancies in runtime_fb_v5.h: RAW64 needs
  color_buffer_allocation 2048 and the RAW64 tile-buffer internal format (35), not v4 "Raw Value".
  bench3: 100/100 f115 clears complete, no js_status 0x58.
- Compact Batch20 transport (xnu 0034 + provider): only nonzero 64-byte job ranges travel (clear: 512 B
  instead of 256 KiB). Kernel ingress for a clear 0.4 ms total. Per commit (steady state, logs quiet):
  64x64 3.58 -> 2.67 ms, 1024x1024 5.42 -> 4.87 ms. A5J5_NO_COMPACT=1 disables it.
- Steady-state commit cost is still ~2.3 ms above the GPU time for tiny clears: next target is the
  userland commit path (encoder/queue/callback bookkeeping) and the kernel 256 KiB snapshot store.
- Shaders (metal33 + PC precompile): metal2vulkan now takes the T830 deviations MetalColorWrites and
  MetalFloatDenormals (ios/metal2vulkan-j5-deviations.patch) and the profile declares shaderFloat16
  (j5_float16, phone and PC). All 79 stored requests: 197 KB -> 46 KB of Midgard code. The plugin accepts
  fragments without the emulated 0x2222 color-write rule (b69 black screen: every pipeline rejected).
  b70 (user: blur/colors perfect): CC/notification gradient 183 -> 68 ms max, narrow_blur 40 -> <5 ms,
  avg batch 6.7 -> 4.7 ms. During interaction the GPU is busy only 22-49% of each second: the next
  bottleneck is CPU-side (synchronous submit/wait per commit, CoreAnimation, provider encode).

### 2026-11-29 — speed: batching, per-draw GPU timing, flat tiler bins
- xnu 0035/0036: 8 AS1 surface windows (base 0x08000000), LRU eviction, stable Query17; the provider tries
  the stable query before draining the batch (20-22 -> 6-10 barriers per 26-draw commit).
- xnu 0037: per-job tiler/fragment GPU time in Batch20 results; provider logs `A5J5 draw gpu` with
  fragment code size/registers (fsN/rM) in each label.
- GPU clock: j5gpufreq=1001 (stock maximum, ASV 931 mV) halves the heavy colour-matrix filter (68 -> 32 ms).
- xnu 0038 + provider: merged render passes (j5passmerge=1): 8 job slots, leader/follower groups share one
  fragment job (one preload/writeback per group). Correct, but frames were dominated by a few heavy draws.
- **Flat tiler bins** (biggest win): the T830 has no hierarchical tiling, hierarchy_mask is a flat bin size;
  the fixed 0x1c7 meant 1024x1024 bins, so every tile walked every primitive. CC shape draws cost
  ~0.29 ms per triangle (v1076: 102 ms). With the finest square-ish bins that fit (750x1334: 128x256):
  v1076 102 -> 6.8 ms, v574 55 -> 4.4, v304 29 -> 3.2. 165-draw CC frame: GPU ~400 -> ~150 ms.
- Provider CPU: one reused 256 KiB job buffer per thread (encode 22 -> 2 ms per 27-draw frame).
  27-draw boot frame 187 -> 146 ms (~83 ms kernel+GPU, ~63 ms CPU).
- Next: asynchronous Batch20 (overlap CPU and GPU), uniform hoisting for the colour-matrix filters.
- Async Batch20 + epoch span cache (provider) and xnu 0039 (16 small 4 MiB AS1 windows besides the 8 large):
  query barriers 10 -> 0-6 per commit; Control Center 1-2 -> 5-6 frames/s, ~50-80 ms per frame (cycle bI).
- Apps: the image build excluded every stock app (only 6 hidden UI services). Added 133 apps from the IPSW, but
  iOS registers apps only when the LaunchServices database is rebuilt
  (/private/var/mobile/Containers/Data/InternalDaemon/F13C62BE-.../Library/Caches/*LaunchServices*.csstore).
  Deleting it with all 133 apps hung the boot (installd never ran; 15 min on the logo). With the 6 base services it
  rebuilt in ~5 min; with Settings, Safari, Photos and Camera added the apps appear and work (bN). One of the other
  ~129 apps blocks the rebuild (to bisect). Wallpaper: files and CollectionsPoster.appex present, no poster
  extension is ever launched (still black). Reduce Transparency draws black/white tile squares (separate bug).
- Settings: ~60-100 draws per frame at ~1.25-1.5 ms each. xnu 0040 (j5slotfast): copy and cache-store only the
  changed job ranges per slot (Panfrost zeroes only the polygon list head): kernel+GPU per draw 0.69 -> 0.49 ms (bQ).
- xnu 0041: defaults G3D 1001 MHz, j5passmerge=1, j5slotfast=1.
- 2026-12-06/07 speed round:
  - j5top (xnu 0043): background daemons used 2-4 cores (ReportCrash on a TTS crash loop, Visual Voicemail
    vmd, ...). J5_TRIM_DAEMONS now drops 30 jobs plus the 3 TTS appexes; idle CPU <1 s per 10 s.
  - backboardd per draw: bV 1.81 ms (texture memo), bAA variant 0 0.64 ms (sparse fingerprint, 4 MiB
    arenas). bAC: 30-60 MB/s of NoCopy images still copied when arenas reset (variant 1 = per-buffer
    IOSurface staging, untested). Buffer textures > 8 MiB staged through IOSurfaces (wallpaper).
  - RAM: XNU had only 736 MiB (0x80000000..0xae000000) of 2 GiB -> continuous re-reads from the PIO eMMC
    (2.8 GB/session). 1408 MiB layout 0x68000000..0xc0000000 (J5_RAM_MIB=1408): xnu 0045 keeps the
    reserved ranges (secure gap 0x7e400000-0x80000000, MFC, dram_init, modem, GNSS) out of the free list
    and the physmap; 0046 fixes the bootstrap scanout mapping that replaced the RAM L2 table (hang after
    the green block). bAD then panicked in kmem_range_init (compressor claim too big for the 4K KVA):
    next try boot-arg vm_compression_limit=188416.
  - Boot ~4.5 min: restored LaunchServices csstores were root:0600 (installed /usr/local/sbin
    j5-root-install predates STAGE/owners), so lsd rebuilt the DB every boot (28 x 5 s MobileGestalt
    Wi-Fi timeouts + 70 s). Installer now writes them 0644.
- 2026-12-08:
  - Black screens bAF-bAL: plugin bugs from 1b8e4d9 (shared-buffer dealloc free()d NoCopy caller pages;
    fingerprint read racing purge). Fixed in metal55; stable bAM.
  - RAM 1408 MiB (0x68000000..0xc0000000, J5_RAM_MIB=1408 + j5modemram=1) works (bAR: 336020 free 4 KiB
    pages = 1.31 GB; storage idle after boot). Needed: xnu 0046 (bootstrap scanout blocks share the RAM L2),
    0047 (16K-aligned holes), 0051 (commpage text VA aligned), 0052 (keep 4 KiB VM pages above 1 GiB: XNU
    switched to 16 KiB pages, a mode this port never used), and the ADT j5-panel canvas moved from
    0x68000000 to 0x66000000. Boot: PosterBoard at ~40 s.
  - xnu 0053: 7 AS1 buffer windows; plugin rotates its 4 upload arenas (texture snapshot cache).
  - Local plugin build on Arch: tools stand-ins in work/localbuild (xcrun -> clang + ld64.lld
    -adhoc_codesign, iPhoneOS 18.2 SDK from Xcode_16.2.xip, compiler-rt @available stub). ~6 s.
