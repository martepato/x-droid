# Power on the iPhone X (Android)

**Status (2026-12-07):** the idle draw with the display off is down from
361 mA (2026-11-26) to 216-227 mA on the build (2026-11-29), still far
above a sleeping iPhone's few tens of mA. The sections below are dated and
in order; a later one overrides an earlier one. What works on the phone:
- **Thermal protection** (2026-11-28, in the build): zones on the SMC's
  battery and board sensors and on the A11's die sensors throttle both CPU
  clusters and the GPU. Under a sustained dEQP load the battery holds at
  39.5-40 C, where it used to climb to 54 C and the phone reset
  ([Thermal protection](#thermal-protection-2026-11-28),
  [die sensors](#the-a11s-die-sensors-2026-11-28)).
- **The GPU off when idle** (2026-11-28, in the build): after one second
  without a job the driver stops the GPU's firmware and the whole GFX power
  domain goes off; the next job boots the firmware again in about 12 ms.
  About 35 mA less ([GPU idle power](#gpu-idle-power-2026-11-28)).
- **CPU deep idle** (2026-11-29, in the build, on from boot): idle cores
  power down and resume through m1n1. 66 mA less with the display off
  (282 -> 216 mA), an hour of use without a hang
  ([CPU deep idle](#cpu-deep-idle-works-in-a-test-boot-66-ma-saved-2026-11-29)).
- **Suspend-to-idle** (2026-11-28 and 2026-11-29): the phone suspends and
  resumes with Wi-Fi loaded, stays associated, and wakes for a packet
  (wake on WLAN) and for Android's alarms (the wake alarm, kernel patch
  0025). A wake by the power button is in the code (`macsmc-input`,
  kernel patch 0018); no test of it on the phone is recorded. Suspended
  with deep idle on, the phone draws 206-212 mA, hardly less than awake
  and idle
  ([s2idle](#s2idle-on-the-phone-2026-11-28),
  [Standby](#standby-alarms-autosuspend-the-floor-2026-11-29)). Android
  suspends by itself only on request
  (`persist.vendor.xdroid.autosuspend=1`, snowcastle 0019), not by default.
  The autosuspend measurement was made by stopping `suspend_blocker` by
  hand; no test of the property itself on the phone is recorded.

Open:
- The remaining 200 mA and more is outside the CPUs. The panel, its DSI
  link and the display pipe stay powered while the screen is off; the
  panel's cold start is not derived, so there is no patch
  ([The panel off](#the-panel-off-with-the-screen-what-ios-does-2026-11-29)).
- The SoC fabric and memory performance states: lowering both by hand
  saved 17-18 mA with the display off. A kernel driver for them (a T8015
  variant of `drivers/soc/apple/apple-pmgr-misc.c`) has been written and
  compiled but never booted, and is not in this repository
  ([SoC fabric and memory](#soc-fabric-and-memory-performance-states-2026-11-29)).
- The GPU firmware's own power-off of the core 40 ms after idle, which is
  what iOS uses: the init-data fields that configure it are not found.
- Thermal: the battery zone's 45, 48 and 50 C trips and `soc-thermal`
  under a GPU-bound load are not checked; `power_allocator` has no power
  model.
- The charger event cycle on the DCSD cable: a replug ends it, the cause is
  not established.

## Measurements

This section is the first measurement, of 2026-11-26, before any of the
work below: left unplugged for a day with the display off, the phone ran
warm and lost most of its charge. (Since then: the list under "What the
16-hour idle showed" is no longer the state of the build. CPU idle
states, system suspend and the GPU's idle power-off exist, see the status
above and the sections it points to; the SoC and memory performance state
registers are known but still not driven. Display off, the build now
draws 216-227 mA.)

From the battery (`/sys/class/power_supply/macsmc-battery`), display off
(backlight 0, display pipe inactive), 20 s averages:

| State | Current | Power |
|---|---|---|
| Idle, display off | 361 mA at 3.67 V | 1.32 W |
| Bluetooth off as well | 357 mA | 1.31 W |

At 1.3 W the iPhone X's battery (about 10 Wh) lasts roughly 7-8 hours; a
sleeping iPhone draws a few tens of mA.

What the 16-hour idle showed (2026-11-26):
- CPU load 0.17; the efficiency cores spent 99% of the time at 300 MHz
  (`cpufreq/stats/time_in_state`): frequency scaling works.
- **No CPU idle states.** `CONFIG_CPU_IDLE` is off and there is no
  cpuidle driver: an idle core only executes WFI. m1n1 sets the A11's
  `SYS_IMP_APL_CYC_OVRD` WFI mode to 2 with retention (`chickens.c`,
  `features_a11`, `SLEEP_CLUSTER`); whether that powers a waiting core down
  is not established. The device tree's top CPU states are commented out
  "until CPU deep sleep is implemented". (Since 2026-11-29: with that
  setting a waiting core stays powered and is only clock-gated; kernel
  patch 0026 adds a power-down state, in the build. See "CPU deep idle".)
- **No system suspend.** `suspend_stats` shows no attempt at all:
  mainline/generic's `suspend_blocker` service holds a wakelock, so Android
  never writes `/sys/power/state` (s2idle is offered). (Since 2026-11-29
  s2idle works and Android can autosuspend on request. See "Standby".)
- **The GPU stays powered**: Fender performance state 1 with the firmware
  running, whether or not there is work (`kernel/powervr-t8015`). (Done
  since, 2026-11-28: the driver powers it down after a second without a
  job. See "GPU idle power".)
- **No SoC or memory performance state** is set (PMGR has only its
  power-domain driver); on the A10 Orchard found Linux left both low, but
  the A11's register is not known. (Since 2026-11-29 the registers are
  known: iBoot leaves the fabric high and memory at its middle state, not
  low, and nothing in the build changes them. See "SoC fabric and memory
  performance states".)
- Wake-ups: about 630 timer interrupts a second over six cores (HZ=1000,
  NO_HZ_IDLE), and scheduler IPIs from user space waking threads on other
  cores; neither is unusual for an idle Android.
- Bluetooth's app crashes now and then (no Bluetooth hardware driver);
  turning Bluetooth off changed nothing measurable. (A Bluetooth driver
  is in the build since 2026-11-26, not confirmed on the phone:
  `docs/BLUETOOTH.md`.)

With the DCSD cable plugged in, the phone's USB re-enumerated every 6-12 s
(the host reset the connection about 6 s after adbd connected, with the
Mac's adb stopped too). Each reconnect made Android post "Charging this
device via USB" with a sound (the media decoder) and the vibration motor,
and SystemUI animated. That is the cable or its port, not the idle drain:
unplugged, the USB controller reads `not attached`.

## How iOS idles the A11's cores (2026-11-26)

From Apple's open-source XNU (xnu-6153.141.1, xnu-7195.141.2, xnu-12377.1.9),
m1n1 at our pin, Asahi's kernel and Orchard's tree; the A11-specific chip
headers (T8015.h, H10.h) were never published. (This is the state of
2026-11-26. Done since, 2026-11-29: m1n1 patch 0003 gives a core that
powered down a way back into Linux, kernel patch 0026 adds the power-down
idle state to `cpuidle-apple`, and snowcastle 0020 enables it in the
Android kernel config. On the phone every core gates in a plain WFI with
the field at its reset value, as read here from XNU. See "CPU deep idle".)
- **Our cores never power down.** `SYS_IMP_APL_CYC_OVRD` bits 24-25 are
  the core's power-down permission (XNU `apple_arm64_regs.h`: 2 =
  `ok2pwrdn_force_up`, 3 = `ok2pwrdn_force_down`, bit 0 `disWfiRetn`).
  m1n1 sets 2 on the A11 (`chickens.c`), so every idle core stays powered
  and only clock-gated.
- **iOS idles in a plain WFI** with the field at its reset value
  (`cpu.c` `cpu_idle`; `force_down` is written only for CPU offline and
  system sleep in `arm64_prepare_for_sleep`, `force_up` only for the
  `wfi=2` debug boot-arg). The hardware then power-gates idle A11 cores:
  XNU has an A11 P-core workaround for a prefetcher bug that "can prevent
  the core from power-gating" in idle (toggling `HID10.DisHwpGups` before
  WFI), and a "resume from non-retention WFI, called from the reset
  vector" path.
- **A power-gated A11 core loses all its state** (m1n1 `utils.c`: "A7 -
  A11 does not support state retention across deep WFI i.e. CPU always
  ends up at rvbar"). It restarts at its reset vector (IORVBAR), and XNU
  re-applies every errata and tuning bit, rebuilds the MMU state and
  restores the saved context (`start.s` `reset_vector` -> `resume_idle_cpu`
  -> `start_cpu` -> `cpu_idle_exit`). Asahi's M1 idle state does not carry
  over: it relies on M1's state retention across deep WFI.
- **Cluster power-down** (`ACC_OVRD` / `ACC_EBLK_OVRD`: `enDeepSleep`,
  `ok2PwrDnSRM`, `ok2TrDnLnk`, `ok2PwrDnCPM`) appears only on the system
  sleep path, as in m1n1's `cpu_sleep(true)`.
- **Today a core that powered down would be lost**: m1n1 points each
  secondary's IORVBAR at its own spin loop, so such a core would restart
  in m1n1, not in Linux.
- Orchard's `drivers/cpuidle/cpuidle-apple.c` (in our tree, not enabled in
  the Android kernel config) offers plain WFI twice, for suspend-to-idle
  only.

## Charger events from the DCSD cable (2026-11-26)

Since the battery ran flat on 2026-11-26, every Android boot over the DCSD
cable (3 of 3; none in the 9 logged boots before) has stopped in first-stage
init. From about 13 s in, the SMC sends three charger events every 6 s: two
together, one a second later, then 4.95 s quiet. `macsmc-power` makes a
power_supply `change` uevent for the battery and the AC supply on each one.
First-stage ueventd waits for 5 s without uevents, so it never ended.
Unplugging the cable for a few seconds ended the cycle each time.

Once booted (19%, cable replugged), 40 samples over 20 s showed `online` 1
throughout, `status` Charging, 190-500 mA into the battery at 3.75-3.78 V,
and no uevents at all in 30 s. So the charger is not dropping out. Something
the SMC reports keeps changing, and replugging resets it. Which event ID it
sends and what changes is not known yet. Guesses: the input-current limit
renegotiated against a 500 mA USB port, or port state left by the
DFU/checkm8 boot over the same cable.

- `device/mainline/generic` patch 0001: power_supply `change` uevents no
  longer restart first-stage ueventd's 5 s wait, so the boot goes on with
  the cycle running.
- Android kernel patch 0010: `macsmc-power` logs each SMC power event with
  CHIS, CHNC, AC-i, AC-n and B0AC (`charger event 0x71...` in dmesg, at most
  20 a minute), so the next cycle shows what the SMC reports.

First log (2026-11-26, 20:10 boot, battery about 35%, DCSD cable). It is
not a full cycle, but it shows what happens: setting full brightness
(2047) at 63 s made the charger drop out, and it came back 5 s later.

| t | event | CHIS | CHNC | B0AC |
| --- | --- | --- | --- | --- |
| 63.0 s | 0x71010100 | 0 (offline) | 0x80 (no charger) | -1066 mA |
| 68.0 s | 0x71010101 | 1 | 0x80 | -531 mA |
| 68.0 s | 0x71060000 | 1 | 0 | -531 mA |

So under a high draw the cable's USB supply sags and the charger cuts
out, retrying after about 5 s. At low battery during early boot that
repeats, which matches the cycle's timing. AC-i and AC-n do not exist on the
A11's SMC (reads fail with -5), so its input current limit cannot be
seen this way. Unconfirmed guess: a replug resets a limit that the
charger had set too high for the port.

Second log (2026-11-27, a dEQP-GLES3 run of about 10 minutes, display on,
battery 46% at the start). Midway through, adb and the DCSD's own serial
adapter both left the Mac, so the cable's internal hub lost power too, not
only the phone's USB link. After reconnecting:
- the battery had fallen to 22% while plugged in;
- with the display on (backlight 690) the charger cycled as above (CHIS 0
  with B0AC -766 to -1301 mA at 3.57 V, back 5 s later), and the phone's
  USB re-enumerated at each drop (`dwc2 ... new device is high-speed` every
  6 s);
- with the display off, `online` stayed 1 for 30 s and the battery took
  540-620 mA.

The cable sat behind four hubs on the Mac (a VIA Labs USB-C adapter, two
Genesys Logic hubs, then the DCSD's own), and macOS allots the phone
500 mA. A sagging hub chain explains the drops under a high draw and the
serial adapter vanishing, but not everything:
- Moved to one Apple USB-C adapter (two hubs with the DCSD's own), display
  off, battery 30%: the cycle went on at a low draw. Every 6 s the phone's
  USB enumerates, the charger comes on (CHIS 1) about 0.4 s later and goes
  off again 1 s after that (CHIS 0, CHNC 0x80, B0AC only -268 to -650 mA),
  then 4.6 s of quiet until the next enumeration. adb cannot stay
  connected through that.
- During the detached depth run (old hub chain, display off) the battery
  rose from 23% to 30%, so the charger was mostly on then.
- With Android's USB gadget unbound for 20 s (`echo "" >
  /config/usb_gadget/g1/UDC` over the serial console), dwc2 still logged a
  bus reset (`new device is high-speed`) every 6 s and the charger kept
  the same rhythm. So the cycle does not come from Android's USB stack.
  Rebinding (`echo 230100000.usbdev > .../UDC`, `setprop sys.usb.config
  adb`) brought the gadget back.
So the 6 s cycle of 2026-11-26 is back, and the draw is at most part of
it. Unplugging for a few seconds ended it then; still to try here.
(Tried the same day after a DFU boot: it ended the cycle again, see the
last bullets below. Why is still not established on 2026-12-07.)
- Left on that cable (display off, serial console busy for four hours),
  the phone lost charge despite being plugged in: Android shut down at low
  battery (`reboot: Power down`), and iBoot logged `Starting low-battery
  precharge` and booted iOS.
- **Under iOS, on the same cable and port, nothing cycles.** The iPhone
  stayed enumerated on the Mac with one USB session for over 20 s (and
  through the following minutes), and macOS's registry showed what iOS
  negotiated for power: `UsbPowerSinkCapability` 2400 (mA) and
  `UsbPowerSinkAllocation` 500. Android's gadget asks for none of that.
  So the cycle comes from what the Linux side does or leaves undone (the
  input current the charger is allowed, or Apple's power-sink request), not
  from the cable alone. Which one is not established.
- Back in Android after a DFU boot, unplugging the cable for a few
  seconds ended the cycle again: no charger events and no USB bus resets
  since boot, adb stayed connected through hours of tests, and the battery
  read Full.
- Long GPU test runs start detached on the phone (`setsid nohup`), with
  the display off, so a drop does not lose them.

## Thermal protection (2026-11-28)

**What happened:** during a 16-minute dEQP-GLES3 run (display off, USB
plugged in at 500 mA) healthd's battery temperature climbed from about 41
to 54.4 C while the battery gave 1.5-1.7 A. About 12 minutes in, the phone
reset into iOS. The serial console showed no panic and no oops, and the
battery was at 74% and 3.87 V, so it was not a brown-out. It looks like a
hardware or firmware thermal protection. Nothing throttled: the kernel had
no `CONFIG_THERMAL`, and Android had no thermal HAL (system_server:
`android.hardware.thermal.IThermal/default` missing from VINTF).

**What iOS does (certain, from Apple's files):**
- `thermalmonitord` with a per-device policy:
  `/System/Library/ThermalMonitor/D221AP-Info.plist` in the iOS 16.7.16 root
  image (`.cache/ios/os.dmg`; `D22AP-Info.plist` is the same file). It runs PI
  controllers per board "hotspot": `MLBHighHS` targets 48 C, `MLBLowHS` 45,
  `BandMLB*` 46/43, `ChargerHighHS`/`ChargerLowHS` 43/38, the die 80 C. Each
  hotspot has a "thermal trap" (iOS's forced cool-down screen) at 58 or
  53 C (`THERMAL_TRAP_LOAD`). The controllers lower CPU, GPU, backlight,
  charger, radio and speaker limits through decision tables
  (`powerZoneParams`: CPU 4420 mW, GPU 5480 mW at most).
- Its sensors: the battery `TG0B`, the PMU's thermistors `TP1A`, `TP2C`,
  `TP3R`, `TP4H`, `TQ0Q` ("PMU tdev1-5"), `TP0Z`/`TP0j` (PMU calibration
  and junction), the PMGR and ACC die sensors (`tempsensor0-6` in the ADT,
  `Th0a`... `Tc2x`), NAND, the microphones' temperature sensors, and
  virtual skin sensors computed from these.
- The device tree (`.cache/ios/adt.bin`): each die sensor
  (`tempsensor,t8015`, "PMGR SOC Die Temp Sensor0-3", "ACC Temp
  Sensor0-2") has alarms at 100 and 120 C. The ACC's SOCHOT, the hardware
  throttle and shutdown, trips at 115 and 125 C (`sochot1`
  `sochot_temp0/1`).
- iOS's kernel CLPC (`/arm-io/pmgr/clpc`, a 12 ms thermal interval) and PPM
  (peak power) are performance controllers. They are not needed for this.

**Sensors Linux reads today:** `macsmc-hwmon` already exposes seven SMC
keys (Orchard's labels in `t8015-common.dtsi`): `TG0B` battery, `TG0V`
battery flex, `TP1d` "forehead", `TP2d` rear camera, `TP3d` cellular radio,
`TP4d` AP SoC, `TP5d` charger. `macsmc-battery`'s `temp` (`B0AT`) is the
gauge's battery reading and matches TG0B. The `TPxd` keys are presumably
the PMU thermistors iOS reads as `TPxA`/`C`/`R`/`H` (same numbers, other
filter suffix; inferred). The die sensors have no Linux driver: Orchard's
`apple_s8003_thermal` is for the A9's register layout, and the A11's
(`sensor-offset-*` in the ADT) differs. That is a separate piece of work.
(Done since, later on 2026-11-28: kernel patch 0017, see "The A11's die
sensors".)

**Measured without protection (2026-11-28, dEQP-GLES3, display off):**
the battery rose about 1 C a minute. The board sensors sat at 63-68 C (TP4d)
and up to 74 C (TP5d). Over 30 s after the load stopped, TP4d fell by about
10 C while the battery kept rising a little. So the SoC board sensor follows
the load within seconds, and the battery lags by minutes.

**The mechanism** (kernel patch 0016, phase-1 patch 0058, snowcastle 0016):
- Thermal zones on the SMC sensors (`t8015-x.dtsi`), through macsmc-hwmon's
  existing thermal registration (`#thermal-sensor-cells`; channel = position
  in `&smc_hwmon`):

  | Zone | Sensor | Trips | Cooling |
  | --- | --- | --- | --- |
  | `battery-thermal` | TG0B | passive 40 C (1 C hysteresis); hot 45 and 48 C; critical 50 C | both CPU clusters, GPU |
  | `soc-thermal` | TP4d | passive 65 C (2 C hysteresis) | performance cluster, GPU |

- Cooling devices: cpufreq's per cluster (`apple-soc-cpufreq` is
  `CPUFREQ_IS_COOLING_DEV`; `#cooling-cells` on the CPU nodes;
  `cpufreq-cpu0` 0-5, `cpufreq-cpu4` 0-6) and the GPU's devfreq
  (`powervr-t8015` registers `devfreq-204000000.gpu` 0-4, capping the
  performance state devfreq may pick).
- Governor `step_wise`: while the temperature is above a trip and rising,
  each poll (2 s battery, 1 s SoC) moves every bound cooling device one state
  further. It backs off as the temperature falls, and releases below the
  trip minus the hysteresis.
- At 48 C the thermal HAL reports Shutdown and the framework powers off
  cleanly. At 50 C the kernel does (`orderly_poweroff`, forced after 10 s:
  `CONFIG_THERMAL_EMERGENCY_POWEROFF_DELAY_MS`). Both are below the 54 C
  of the reset.
- Android: Linaro's thermal HAL (`hardware/linaro/libpm`, mainline/common's
  `TARGET_THERMAL_HAL := linaro-libpm`) reads the zones over thermal netlink
  (`CONFIG_THERMAL_NETLINK`) and forwards trip crossings with the severities
  in snowcastle's `configs/thermal/thermal.json`: battery Light 40, Severe
  45, Shutdown 48; SoC Light 65.

Why these values: iOS keeps the board hotspots at 43-48 C; for the
battery 40 C leaves room for the minutes of lag before the 45 C goal. 65 C
on TP4d sits at the top of what a heavy load reached unthrottled, so it
catches GPU-heavy bursts before the battery notices without throttling
ordinary use. The battery's critical trip stays below the observed reset.

**Measured with protection (2026-11-28):** a test boot with the kernel
and device tree built on the Mac (`build-kernel-mac.sh`'s toolchain on
the Android tree; `payload-test.sh --kernel ... --dtb ...`, booted with
`MODE=android-test`), the build's modules, and phase-1 0058's GPU module
loaded by hand. The load was dEQP-GLES3 in 2000-case chunks back to back,
with no cool-down pauses (the run that reset waited between chunks while
the battery was above 42 C), display off, USB plugged in:
- over 18 minutes the battery stayed at 39.4-39.5 C, peaking at 39.6 C
  (start 39.4 C); unprotected, the same load added about 1 C a minute;
- the battery stopped discharging (current 0 against 1.5-1.7 A);
- all three cooling devices settled at state 2-3: efficiency cores
  capped at 672 MHz, performance cores at 1332 MHz, GPU at 480 MHz (49
  state changes each in 18 minutes);
- the SoC board sensor stayed at 46-50 C, so `soc-thermal` never engaged;
- the price is speed: the run reached the chunk in 17 minutes that it
  reached in 10 unthrottled.

**The build (2026-11-28, evening):** the build machine's kernel has the
three zones (`macsmc-battery`, `battery-thermal`, `soc-thermal`) and the
thermal HAL runs (`vendor.hal_thermal`). Under dEQP-GLES2, dEQP-GLES3 and
Skia's GMs back to back (about 30 minutes) the cooling devices sat at
state 2 and the battery at 40 C (the SoC sensor up to 50 C); the test
script's 42 C pause never triggered (before: 53 pauses in one run).

Not yet checked: the 45/48/50 C trips and `soc-thermal` under a
GPU-bound load.

Open: the A11's die sensors (`tempsensor,t8015`) would give a real SoC zone
like iOS's 80 C die target, and its power model would allow the
`power_allocator` governor instead of step_wise's equal steps.
(The die zone is done since, later on 2026-11-28: kernel patches 0017 and
0020, in the build, see "The A11's die sensors". The trips above and
`power_allocator` are still open on 2026-12-07.)

## GPU idle power (2026-11-28)

**What iOS does (certain, from the pinned iOS 16.7.16 kernelcache,
`com.apple.AGXG10P`):**
- AGXAccelerator reads `gpu-idle-off-delay-ms` (default 0),
  `gpu-fender-idle-off-delay-ms` (default 40) and
  `gpu-fw-early-wake-timeout-ms` (default 5) at start-up
  (`0xfffffff006b7fb70`...`fc48`); the D221 ADT's `sgx` node sets none of
  them, so the defaults apply. The GPU core goes off 40 ms after it went
  idle and the firmware wakes it on the next kick.
- The firmware does it, not the kext: AGXG10P has AGXFender methods for
  an idle timer and a ConfigRAM sequence (`writeTimerSleepControl`,
  `readTimerPowerInterruptStatus`, `writeConfigRAMCommand32/64`,
  `isPoweredOffWaitingForKicks`, `didGPUWakeUp`), but on the A11 as on the
  A10 (Orchard's FENDER.md) every one of them is a panic stub
  (`0xfffffff006b93d5c`... one per `0x34` bytes, each loading
  `agxk_fender.h`). Only `G10::AGXFenderCommon::setGPCPerformanceState` is
  real. So the delays reach the firmware, presumably through the init data
  (where is not derived), and the firmware's own power code
  (`agfPowerHandlePowerUp`, `agfPollFenderReg` on the A10) gates the core
  through the Fender, which its I/O table maps.
- The GFX coprocessor itself is shut down only for system sleep: its ADT
  node `iop-gfx-nub` has `shutdown-sleep` and `power-managed`, and
  AGXFirmwareKextRTBuddy changes RTKit's power state to Sleep
  (`"Power state change to Sleep did not complete!"`).

**Why not the same way here:** our init data (the lab's, `kernel/gfx`)
leaves the firmware's idle power-off unconfigured: 2 s of idle never re-ran
its power-up path (GPU-DRIVER.md, K2c-1). A host-requested Fender state 0 under
the running firmware would power the core off without the firmware
knowing, and its power-up path (MMU roots, init sequences) would not run
before the next job. Finding the init-data fields that carry
`gpu-fender-idle-off-delay-ms` (AGXAccelerator `+0x1948`, read at
`0xfffffff006b7fbc8`) would give iOS's 40 ms core power-off with the
firmware kept running; that is the next step.

**What the driver does (phase-1 0070, `kernel/powervr-t8015`):** the
host does the whole of it, the way iOS sleeps:
- after `powervr_t8015.apple_idle_off_ms` without a job the firmware stops
  exactly as for a restart (`pvr_apple_fw_stop()`: Fender state 0, RTKit
  to Sleep, run bit cleared), its mailbox stops
  (`apple_rtkit_mbox_stop()`), and the runtime PM reference is dropped. With
  the GPU and its mailbox runtime-suspended, genpd turns the GFX domain
  (`ps_gfx`, PMGR `0x232080338`: coprocessor, Fender, GPU) off;
- the next render or compute job takes the reference again, which turns
  the domain on, and boots the firmware from a clean image with fresh
  init data and the base job (`pvr_apple_wake()`), as 0047's restart does.
  Client state lives in the clients' VMs and buffers, not in the firmware;
- if Fender state 0 is not acknowledged the domain stays on: cut with the
  core on, the Fender wedged until a reboot (GPU.md, lab session 6);
- system sleep: the scheduler is held, the firmware stopped the same way,
  and the device runtime-suspended. Without that, genpd cuts `ps_gfx` at
  suspend under the running firmware;
- `apple_sleeps`, `apple_wakes`, `apple_wake_us` (read-only parameters)
  count what it did. `apple_idle_off_ms` defaults to 1000 (phase-1 0071).

**On the phone (2026-11-28, test boot: the Mac-built kernel with Android
patches 0017-0019, the module with 0070 loaded by hand, display off,
`charge_behaviour` = `force-discharge` so the battery carries the phone on
the cable):**
- after one second without a job the GPU is runtime-suspended and the
  GFX domain reads `off-0` in `pm_genpd_summary`;
- the next job (`gles-test suite`) boots the firmware again in 11.6-12.1
  ms (`apple_wake_us`) and passes, identical to the reference; five
  power-downs and four wakes in the session, no error;
- battery current, three pairs of 60 s averages:

  | Round | GPU on, idle | GPU powered down |
  | --- | --- | --- |
  | 1 | 306 mA | 260 mA |
  | 2 | 303 mA | 277 mA |
  | 3 | 291 mA | 257 mA |

  About 35 mA less (300 against 265 mA at 4.16 V: 0.15 W, a tenth of the
  idle draw). Two earlier 30 s pairs: 314/248 and 287/276 mA.
- `rmmod` of the module while the GPU was powered down panicked the phone
  (2026-11-28): the devm action that clears the Fender run bit at unbind
  read Fender `+0x2048` with `ps_gfx` off, an asynchronous SError. Phase-1
  0062 (ROBUSTNESS) makes it act only while the firmware is booted. An
  audit of every other path that reaches GPU registers found none that
  can run with the domain off: register accesses are behind `booted`
  (which implies the runtime PM reference) or inside a boot that holds
  it (set/perf state, TLB and MMU-root writes, fault logs, waits,
  restart); devfreq's status, the thermal cooling device (a PM QoS cap)
  and the counters touch no hardware; debugfs has no Apple files;
  shutdown, removal and system sleep stop the firmware only when booted;
  a job racing the idle worker is serialized by `job_lock`, and the
  worker re-checks the idle time and drops its reference after unlocking,
  which a concurrent wake's `pm_runtime_resume_and_get()` balances.
  0062 is in the build's module since the evening of 2026-11-28; no
  `rmmod` after an idle power-down is recorded with it, so the fix itself
  is not confirmed on the phone.
- On the build (2026-11-28, evening; the build's own module with
  0060-0063 and 0070/0071): in the stress run the GPU powered down and
  back up between jobs, 147 firmware boots (`docs/GPU-DRIVER.md` K4n),
  and it stayed powered down through an s2idle cycle, its next job waking
  it in 11.7 ms ("s2idle on the phone", below).
- With the firmware's own 40 ms core power-off (iOS's way, once its
  init-data fields are found) the saving would come during use too; the
  host's power-off costs a 12 ms boot after each idle second. (Still
  open on 2026-12-07: those fields are not found. So while the GPU has a
  job at least once a second, nothing of it is powered off between jobs.)

## The A11's die sensors (2026-11-28)

**From Apple's files (certain):** the ADT has seven `tempsensor,t8015`
nodes. tempsensor0-3 ("PMGR SOC Die Temp Sensor0-3") share the PMGR block
at `0x2320bc000` with a stride of `0x200`; tempsensor4-6 ("ACC Temp
Sensor0-2") share the CPU complex's block at `0x208eb0000`. Each node
names its registers (`sensor-offset-CTL0-set/clr`, `CTL1`, `CTL2`,
`status`, `readSum`, `readCnt`, `alarm0-3`, `readBK`, `readBK1`), alarms at
100 and 120 C (`alarm0-temp`, `alarm1-temp`), `invokes-sochot`, and
`sensor-AvgMax`. iOS's AppleT8015TempSensor (a subclass of
AppleT700XTempSensor in `com.apple.driver.AppleEmbeddedTempSensor`) reads
the temperature as `readl(base + readBK) & 0xffff` and scales it by 1/64
(`0xfffffff0058be6d4`: `* 100 * 2^-6` for its hundredths of a degree); in
AvgMax mode `readSum / readCnt` is the average and `readBK1 >> 16` the
maximum, both in the same unit. No calibration on the host: the hardware
converts.

| Sensor | `readBK` |
| --- | --- |
| PMGR 0-3 | `0x2320bc000` + `0x4000` + `0x200 * n` |
| ACC 0-2 | `0x208eb0000` + `0x4000` + `0x10 * n` |

**On the phone (a throwaway module reading them once, display off, idle):**
PMGR 46.5-50.8 C, ACC 47.9-49.2 C, while the SMC's TP4d (the board next to
the AP) read 40 C. CTL0 reads 1 (running), CTL1 `0xea60`, status
`0x13f00`/`0xf00`; `readSum`/`readCnt` are 0 (AvgMax not enabled by
iBoot), so only `readBK` is used. Two ACC reads 2 s apart were identical
to the bit, PMGR ones moved by 1-4 C; whether the ACC sensors update as
often is to be seen under load. (They do: the load test below.)

**Kernel patch 0017:** `apple_t8015_thermal` (hwmon `t8015_die`, thermal
sensors 0-6 and 7 = the hottest) and the `die-thermal` zone on sensor 7:
passive at 80 C (iOS thermalmonitord's die target) on both CPU clusters and
the GPU, polled every 250 ms and every 100 ms while it throttles. No
critical trip: the sensors' alarms (100, 120 C) and SOCHOT (115 C) are the
hardware's backstop, and a burst must not power the phone off. Snowcastle
0018 enables it and gives the HAL Light 80, Severe 95. (This is the first
version. The patch as it is now averages the zone and throttles from
75 C, and 0020 adds its own trend; both below.)

**Measured with the driver as a test module (2026-11-28, no die zone
yet):** idle 45.4-49.6 C. Six busy CPU loops (one per core) for 20 s,
in C:

| t | PMGR 0 | PMGR 3 | ACC 0 | ACC 1 | ACC 2 |
| --- | --- | --- | --- | --- | --- |
| 0 s | 48.6 | 45.8 | 50.2 | 48.0 | 48.5 |
| 2 s | 96.7 | 54.4 | 85.0 | 94.9 | 104.5 |
| 10 s | 112.2 | 65.1 | 98.1 | 108.5 | 121.8 |
| 15 s | 115.7 | 68.9 | 102.3 | 112.5 | 125.4 |
| 20 s | 115.0 | 71.8 | 104.3 | 112.4 | 123.5 |
| 8 s after | 69.2 | 66.9 | 70.9 | 68.6 | 68.4 |

**The die zone on the phone (2026-11-28, the test boot with 0017):**
`die-thermal` binds both CPU clusters and the GPU's devfreq. A burst of six
busy loops with the trip at 80 C: the zone stepped the clusters to states
1-2 (efficiency cores 972-1272 MHz, performance cores 1812-2064 MHz) and
held 78-89 C for 5 s, then one reading of 96.5 C ended the test (the stop
was at 90 C; the reading jumped 11 C in 250 ms). With the trip lowered to
72 C and four loops: 76-89 C over 4.5 s, still climbing, stopped at 89.7.
Three seconds after either load the die was at 62-67 C.

The readings of the hottest sensor jump by 3-11 C from one 250 ms read
to the next under load, so step_wise's trend flips at every poll and it
alternates between states 1 and 2 instead of stepping on: it slows the
climb but does not stop it. Kernel patch 0017 therefore now gives the
zone an exponential average over four polls (a jump of more than 20 C
passes at once) and throttles from 75 C. That version is built, not yet
booted. (Booted the same day: next paragraph.)

**The averaged zone on the build (2026-11-28, kernel patches 0017-0019,
ROBUSTNESS's GPU module, display off, battery 39.3 C):** `die-thermal` binds
both clusters and the GPU and the HAL lists it (Light 80, Severe 95).
Three busy CPU loops, sampled every 100 ms, stopped at a 90 C raw reading:

| t | hottest (raw) | zone (averaged) | E-cores | P-cores |
| --- | --- | --- | --- | --- |
| 0 s | 54.1 | 53.9 | state 1, 1272 MHz | state 1, 2064 MHz |
| 0.5 s | 79.2 | 75.6 | 1, 1272 | 1, 2064 |
| 2 s | 83.3 | 82.3 | 1, 972 | 2, 1812 |
| 4 s | 86.5 | 85.5 | 1, 972 | 2, 1812 |
| 6 s | 88.5 | 88.1 | 1, 972 | 1, 1812 |
| 6.9 s | 90.7 | | stopped | |

Three seconds after the stop: 61-62 C. (State 1 at the start came from the
battery zone: the battery sat at 39.2 C, inside its 40 C trip's 1 C
hysteresis after ROBUSTNESS's runs.) The average works (zone and raw agree
within 1-4 C, no spikes), and the zone engages at 75 C within half a
second, but it does not hold the die there: step_wise kept switching each
cluster between states 1 and 2 every poll while the die rose by about
2 C a second. Its trend (this poll against the last) still flips on the
averaged readings. Kernel patch 0020 has the driver report the trend
itself (the average against the one half a second earlier; falling only
on a 1 C drop, rising on any rise or while the die is more than 3 C over
the trip), so step_wise keeps stepping up. Built, not yet booted.
(Booted the same evening: "The die zone on the build, with 0020", below.)

The unthrottled run shows that the ACC sensors do update (the identical
idle reads were a quiet die),
the die follows the CPUs within a second, and unthrottled it reaches the
CPU complex's SOCHOT level (115/125 C) in 10-15 s, where something
(presumably SOCHOT) held it. The battery and board zones never notice a
burst like that. Too hot for a test: from now on test loads stop at a
90 C die reading.

### The die zone on the build, with 0020 (2026-11-28, evening)

The build-machine kernel with Android 0017-0020 and three busy CPU loops
for 20 s (stop limits: a 90 C raw die reading, a 47 C battery): the
averaged `die-thermal` zone held 72-77 C, the hottest raw sensor peaked
at 83 C, and step_wise moved the clusters between states 2 and 4 (the
E-cores down to 453 MHz, the P-cores to 853 MHz) instead of flipping
between 1 and 2. Three seconds after the load the die read 61 C. Before
0020 the die climbed 2 C a second to 90.7 C in 7 s. The battery stayed at
39.4 C.

## power_allocator: not yet (2026-11-28)

The `power_allocator` governor splits a power budget between cooling
devices by their power models. There is none to give it: the CPU OPP
tables (`mistral_opp`, `monsoon_opp`) have frequencies and levels but no
voltages and no `dynamic-power-coefficient`, so `apple-soc-cpufreq`'s
`cpufreq_register_em_with_opp` registers no energy model, and the GPU's
table is m1n1's frequencies only. What Apple's files offer: the ADT's
`sgx` node carries iOS's GPU power estimate (`gpu-pwr-calc-coeff0-2`,
`gpu-pwr-calc-static`, `gpu-pwr-perf-scale0-4` as IEEE floats,
`gpu-device-max-power` 0x1428 = 5160 mW), thermalmonitord's
`powerZoneParams` cap the CPU at 4420 mW and the GPU at 5480 mW, and the
PMGR node has `voltage-states*` tables and per-domain energy counters
(`energy-counters`: "CPU0 Energy"... "GPU"), which would allow measuring
the power per OPP instead of guessing it. Until such a model is derived,
step_wise with the die zone (fast) and the battery zone (slow) is what
throttles.

## System suspend: what it takes (2026-11-28)

(This section is the analysis before the first suspend. Since then: s2idle
ran on the phone the same day, next section; the wake alarm and Android's
autosuspend followed on 2026-11-29, "Standby"; and the CPU power-down
idle state it asks for is in the build since 2026-11-29, "CPU deep idle".)

**Why Android never tries:** mainline/generic sets
`TARGET_SUPPORTS_SUSPEND := false`, which installs mainline/common's
`suspend_blocker` service (it holds a wakelock for ever). On the phone
`dumpsys power` also showed audioserver's `AudioMix` partial wakelock held
for over 12 minutes with the screen off, which would block autosuspend as
well.

**What the kernel offers:** `/sys/power/state` = `freeze mem`,
`mem_sleep` = `[s2idle]` only. There is no PSCI and no platform suspend,
so "mem" is suspend-to-idle: user space frozen, devices suspended, every
CPU in the idle loop. Without a cpuidle driver (`CONFIG_CPU_IDLE` off) that
loop is a plain WFI with the timers still running, so s2idle saves no more
CPU power than today's idle; it saves the wake-ups of user space and
whatever the device drivers turn off. (Since 2026-11-29 the build has a
cpuidle driver, and s2idle takes its power-down state: 206-212 mA
suspended against 230-238 mA without it. The timers still run in s2idle.)

**What iOS does instead (certain, ApplePMGR/AppleT8015PMGR strings and the
ADT):** suspend-to-RAM. ApplePMGR knows `SLP_S2R`, `SLP_DDR` and `AWAKE`
PMGR events, "Preparing SEP for sleep", "Starting S2R timer", per-domain
sleep depths (`_setPwrGateSleepDepth`), and the AP wake sources of the
ADT's `pmgr` `ap-wake-sources`: AOP GPIO IRQ4 and IRQ6, AOP CPU wakeup and
outbox, NUB wakeup, NUB GPIO IRQ2, the AP watchdog, `NUB.APWakeupTime` (an
always-on wake timer), NUB SPMI, SMC CPU wakeup and outbox. In S2R the AP
loses power and comes back through iBoot's warm-boot path, which Linux
cannot use (Asahi does not either; M1 Linux uses s2idle with its CPU deep
WFI). So for us the real saving needs the CPU power-down idle state of the
plan below (its resume path through IORVBAR), used by s2idle as well.

**What breaks at suspend today (from the code):**
- genpd turns off, at suspend, every power domain whose devices count as
  suspended, and a device without PM callbacks or runtime PM counts as
  suspended. That would cut the SMC (`smc_cpu`: power button, battery),
  the PMP, the display pipe (its state is iBoot's; `h10p` cannot rebuild
  it), the serial console, Bluetooth's UART, `i2c3` and the USB device
  controller, none of which come back. Kernel patch 0019 marks these
  domains always-on (they are on all the time anyway). NVMe (`ans2`,
  already always-on) shuts its controller down and resets it on resume,
  the same path a kexec takes, which works on the phone.
- The GPU: with its firmware running, genpd would cut `ps_gfx` under it
  (the wedged-Fender case); phase-1 0070 stops it first.
- The power button wakes s2idle through `macsmc-input`
  (`pm_wakeup_dev_event`; the SMC mailbox interrupt is `IRQF_NO_SUSPEND`,
  `ps_gpio` always-on "for button and PMU wake IRQs over s2idle"), but the
  driver dropped the press itself, which Android needs to turn the screen
  on: kernel patch 0018.
- Touch (`apple_z2`) and NVMe have suspend/resume; Wi-Fi (brcmfmac PCIe)
  and USB (dwc2) have theirs, untested here. USB drops during suspend.
  (Tested the same day, next section: dwc2 suspends and resumes;
  brcmfmac's suspend failed until kernel patch 0021.)
- No RTC driver, so Android's alarms cannot wake the phone. (Corrected
  2026-11-29: there is an RTC, but it has no alarm. Kernel patch 0025
  adds a wake alarm. See "Standby".)

**A test that cannot lose the phone:** a test module (`pw-s2wake`, not
committed: `/Volumes/xdroid-kbuild/pw-s2wake`) arms an hrtimer when a
suspend starts and calls `pm_system_wakeup()` from it. Without cpuidle
the timers keep running in the s2idle loop, so the system resumes by
itself after N seconds, with no button press. The serial console stays
(uart0 kept on, `no_console_suspend` on the command line).

## s2idle on the phone (2026-11-28)

The build-machine images with kernel patches 0017-0019, ROBUSTNESS's GPU
module (0060-0063 with 0070/0071), display off. Suspend was entered by
writing `mem` to `/sys/power/state` from a detached script (with no
`wakeup_count` written, Android's wakelocks do not stop that write), and
the test module `pw-s2wake` woke the phone after a fixed time: without a
cpuidle driver the timers keep running in the s2idle loop, so its
hrtimer calls `pm_system_wakeup()` on time, with no button press.

1. **First attempt: aborted.** brcmfmac's PCIe suspend timed out entering
   D3 (`brcmf_pcie_pm_enter_D3: Timeout on response for entering D3
   substate`, -5), so the PM core resumed everything after 2.6 s:
   `suspend_stats` fail 1, `last_failed_dev` `0000:01:00.0`, step
   `suspend`. The phone carried on; nothing else complained.
2. **With the Wi-Fi driver removed** (`svc wifi disable`, `rmmod
   brcmfmac_wcc brcmfmac`): **suspended and resumed.** 15 s in s2idle,
   the timer fired once, `suspend_stats` success 1. On the way NVMe shut
   its controller down (`NVMe shutdown start`, `saveCtx` 45 ms) and booted
   ANS again on resume (`RTKit: Initializing`, "boot mode normal"), dwc2
   suspended and resumed the gadget and re-enumerated (adb gone for about
   15 s, back by itself), the GPU stayed powered down through it and its
   next job woke it in 11.7 ms (`gles-test suite` identical). After
   `keyevent 224` the lock screen drew normally; SurfaceFlinger, the
   display pipe and the backlight came back as before.
3. **A 60 s s2idle, measured** through the battery's charge counter
   (`charge_counter`, which falls by the current in mA each second:
   18907 in 60 s awake, display off, GPU powered down, = 315 mA, matching
   `current_now`): 14236 in 60.2 s suspended = **237 mA**, against 315 mA
   awake and idle. The phone resumed again (success 2).

The Wi-Fi driver went back in afterwards (`modprobe brcmfmac_wcc`, Wi-Fi
on, firmware loaded).

4. **With Wi-Fi loaded** (later that evening, brcmfmac built from the
   tree with kernel patch 0021, swapped in as a module): the firmware
   acknowledged D3 within 3 ms, s2idle succeeded 4 times out of 4 (three
   with Wi-Fi on in Android, one off), and every resume was hot (no
   firmware reload, Android kept Wi-Fi on, scans worked at once).
5. **With runtime deep sleep** (0022 as a module): three more cycles,
   each starting with the Wi-Fi chip in deep sleep; suspend woke it
   (about 2 ms), D3 was acknowledged, resume hot.

**What blocks real savings:**
- **Wi-Fi:** brcmfmac's D3 entry timed out on the BCM4357, which aborted
  every suspend while the driver was bound. **Fixed the same day by
  kernel patch 0021:** Apple's firmware acts on D3 only in its in-band
  deep sleep mode, with mailbox data sent as messages on the control
  rings, as iOS does (`docs/WIFI.md`, "Suspend: the D3 handshake"). With
  it, four s2idle cycles in a row succeeded with Wi-Fi loaded (on and off
  in Android), each resume hot: same `wlan0`, Wi-Fi still on in Android,
  scans at once. Kernel patch 0022 then lets the chip deep-sleep while
  idle (in-band, as iOS): measured with `force-discharge`, screen off,
  not associated, 285 mA with 0021 against 284 mA with 0022 (three
  alternating 60 s pairs), so no visible gain in that state; associated
  is untested. (Measured since, 2026-11-28: associated, 281 against
  265 mA, `docs/WIFI.md`.) Kernel patches 0023/0024 (wake on WLAN): Wi-Fi
  stays associated over s2idle and a packet addressed to the phone wakes
  it; suspended current 221-222 mA associated against 224-227 mA without
  (which disconnects). 0023 keeps the PCIe power domain on over suspend
  only while Wi-Fi is armed for wake.
- **The CPUs:** s2idle saves only 25% (237 against 315 mA) because every
  core still sits in a clock-gated WFI: without the power-down idle state
  and its IORVBAR resume path (plan item 1) the A11 never power-gates a
  core or a cluster, asleep or not. An iPhone asleep draws a few tens of
  mA, in suspend-to-RAM. (Done since, 2026-11-29: with the power-down
  idle state s2idle draws 206-212 mA, about 22 mA less than without it.
  See "CPU deep idle".)
- **What stays on in s2idle** by 0019 (the display pipe, PMP, SMC, USB)
  and the SoC/DRAM performance states nobody lowers (plan item 4). (Still
  so on 2026-12-07.)
- **Android:** `suspend_blocker` (mainline/generic) still holds its
  wakelock, and nothing wakes the phone for alarms (no RTC driver). With
  Wi-Fi fixed (0021) and a wake source for alarms, dropping `suspend_blocker` on
  D221 would let Android autosuspend; the power button already wakes it
  (macsmc-input) and 0018 delivers the press. (Done since, 2026-11-29:
  the wake alarm is kernel patch 0025, and snowcastle 0019 stops
  `suspend_blocker` on request. See "Standby". The power button's wake
  is read from the code; no test of it on the phone is recorded.)

## Standby: alarms, autosuspend, the floor (2026-11-29)

The build of 2026-11-29 (persistent /data, Wi-Fi with D3 and wake on
WLAN: kernel patches 0021-0024, 0017-0020, phase-1 0060-0063 and
0070/0071), display off, Wi-Fi connected. Currents from `charge_counter`
over 10 minutes with `charge_behaviour` = `force-discharge`.

**A wake source for Android's alarms.** The phone's RTC
(`rtc-apple-pmic`, the PMU's counter over SPMI, rtc0) reads and sets the
time but has no alarm, so alarmtimer had no RTC and Android's alarms could
not wake a suspended phone. The SMC's RTC (`rtc-macsmc`, key `CLKM`) needs
an mfd cell and a device-tree node, and has no alarm either. iOS wakes the
AP for time through the PMU (`ap-wake-sources`: `NUB.APWakeupTime`,
`NUB.SPMIAPIRQ`), whose alarm has no Linux driver. Meanwhile kernel patch
0025, `rtc-xdroid-wake`: an RTC whose alarm is an hrtimer that reports a
hard wakeup. Without cpuidle the timers keep running in s2idle, so it ends
the suspend on time. On the phone (the same file built out of tree,
CRCs from the phone's modules): alarmtimer took it (`alarmtimer.0.auto`),
`wakealarm` +25 s woke an s2idle on time, and in autosuspend it woke the
phone for Android's alarms. It stops working once s2idle freezes the tick
(a cpuidle state with `enter_s2idle`); then the PMU's alarm is needed.
(The cpuidle driver in the build since 2026-11-29 has no `enter_s2idle`,
and the alarm still ends a suspend with it: "s2idle with the state on",
below.)

**Wake on WLAN works:** a ping from the Mac during s2idle woke the phone
at once (first reply 0.3 s).

**What kept Android awake with the screen off** (`dumpsys
suspend_control_internal`, `dumpsys power`):
- `suspend_blocker` (mainline/common), by design;
- audioserver's `AudioMix` wakelock, for ever after the first sound: the
  AOSP example audio HAL's primary output opens ALSA card 0, which the A11
  has none of (`proxy_open() pcm_is_ready() failed ... card (0)`), the
  stream goes to ERROR, AudioFlinger's writes fail (`Frames written: 0`),
  SystemUI's sound tracks never drain and the mixer never goes to
  standby. A notification sound at 15:06 brought it back after a
  restart of audioserver. The HAL has a switch for this,
  `ro.boot.audio.tinyalsa.ignore_output` (a real-time stub instead of
  ALSA); snowcastle 0019 sets it on D221.

**Autosuspend on the phone** (`stop suspend_blocker`, audioserver
restarted, ringer silent so no sound came back): Android suspended by
itself. In 650 s it suspended 15 times, 629 s of it (97%) in s2idle,
waking about once a minute for its alarms (rtc-xdroid-wake fired 12
times; 3 suspends were refused by alarmtimer, -EBUSY, an alarm under 2 s
away, as designed).

| 10 minutes, display off | Average |
| --- | --- |
| Awake (`suspend_blocker` held) | 268 mA |
| Autosuspend, `AudioMix` back after 3 minutes | 256 mA |
| Autosuspend, 97% in s2idle | 252 mA |

So suspend now works end to end, and saves 6%: **the s2idle floor is
about 250 mA.** (Later the same day, with CPU deep idle: 206-212 mA
suspended, see "s2idle with the state on" below.) In s2idle every core
still idles in a clock-gated WFI (no power-down without the resume path
below), and the domains kept on for s2idle (0019) include the whole
display pipe and the MIPI DSI link: the panel is dark but not powered
off (GPU-DRIVER.md: its power-off sequence is not derived). Those two,
then the SoC/DRAM performance states, are where standby power is;
Android's side is done (snowcastle 0019: the audio fix, autosuspend on
request, the wake alarm). Autosuspend is not the default: it needs `setprop
persist.vendor.xdroid.autosuspend 1`, because adb over USB drops whenever
the phone suspends. The park boot below lists `rtc_xdroid_wake` among
what was normal; whether the build loaded it by itself is not said. No
test of the audio switch or of the property from the build is recorded.

Restored afterwards: `suspend_blocker` running, ringer normal,
`pw-s2wake` unloaded. `rtc-xdroid-wake` stays loaded (alarmtimer holds it).

## CPU deep idle: works in a test boot, 66 mA saved (2026-11-29)

(The section is in the order of that day. Its outcome: the state is in
the build and on from boot, see "In the build" and "Booted from the
build" at the end of this section. The figure to quote is 66 mA with the
display off, 282 -> 216 mA.)

**Step 1, the park test: first boot hung in m1n1 (2026-11-29), fixed.**
The first boot (`x-droid.park=30`, the build of 2026-11-29) stopped
CPU 4 ("Presumed stopped") and then hung at "Stopping CPU 5". The cause
is in m1n1 patch 0002: it stopped cores while the other secondaries
still waited in WFI for their IPI (m1n1 starts in IPI mode), where
`smp_stop_secondaries()` switches them to WFE first. On the A11
(`SLEEP_CLUSTER`) a P-core's `cpu_sleep(true)` sets `ACC_OVRD` deep
sleep for the whole P-cluster, so CPU 5, idle in WFI, powered down with
CPU 4 and never answered the next `smp_call`. 0002 now calls
`smp_set_wfe_mode(true)` before parking (kboot sets WFE mode before the
kernel anyway). It needs a new m1n1 (`STEP_KERNEL=0 STEP_INITRAMFS=0
STEP_PAYLOAD=0 scripts/build/build-bootchain.sh` on the build machine),
then:

    scripts/host/payload-test.sh --m1n1 <new m1n1.bin> x-droid.park=30
    MODE=android-test scripts/host/boot.sh           # DFU

then the same 10-minute `charge_counter` measurement as for standby (display
off, force-discharge), against the build. Linux then runs on the
remaining cores (kboot drops parked CPUs from the device tree), so it is
a measurement, not a configuration. **Do not boot `x-droid.park=e`**
(E-cores 1-3): the E-cluster's `EBLK_OVRD` deep sleep is cluster-wide
too, and the E-cluster holds the boot CPU, which then risks powering down
with the cluster at a WFI under Linux and not coming back.

**Result (2026-11-29, second boot with the fixed m1n1): the P-cluster
off saves 26 mA.** m1n1 parked CPUs 4 and 5 ("Presumed stopped", then
WFE mode and the kernel); Android came up on CPUs 0-3 (`nproc` 4,
`possible` 0-3), everything else normal (persistent `/data`, GPU,
`rtc_xdroid_wake`, Wi-Fi connected). Same measurement as the 268 mA
baseline (awake, `suspend_blocker` held, display off, force-discharge,
`charge_counter` over 600 s, Wi-Fi connected, load average under 0.1,
die 48 °C):

| 10 minutes, display off | Average |
| --- | --- |
| All six cores (baseline, above) | 268 mA |
| P-cores parked, run 1 | 242 mA |
| P-cores parked, run 2 | 241 mA |

So an idle P-cluster in clock-gated WFI costs about 26 mA (10% of the
awake floor), more than autosuspend saved (252 mA). That is the most a
P-core power-down in idle can win while they are idle; the E-cores' share
is unmeasured (`park=e` is unsafe, above) and comes with step 3. Steps 2-4
are worth doing. (Later the same day, with deep idle on the other cores,
parking the P-cluster showed no sign of a gain: "The P-cluster parked on
top of deep idle".)

**Step 2, the resume path: m1n1 patch 0003 (compiled, not booted; booted
later the same day, "Booted 2026-11-29" below).** A
powered-down A11 core restarts at its IORVBAR, which m1n1 points at its
own `_vectors_start` (m1n1 `smp.c`; on the A11 the system registers are
unlocked and m1n1 writes it without the lock bit). m1n1's image is
memreserved, so its code and tables survive under Linux (the spin tables
of a kexec live there too). With the payload variable `x-droid.cpuidle=1`:
- kboot publishes `/chosen/x-droid,cpu-resume-table` and `-entries`: a
  128-byte slot per secondary core (one cache line each, so the kernel only
  ever cleans or invalidates its own), holding the core's MPIDR with a
  valid bit, the kernel's resume entry, CYC_OVRD as the core came out of
  reset at boot (noted before `init_cpu()` changes it), and a resume
  count;
- the reset vector first walks the table with the MMU off, registers
  only, before anything touches the UART (the kernel's console). A slot
  with an entry gets its own stack and `xdroid_resume_c()`:
  `init_cpu()` without printing (OSLAR, the HID4/EHID4 bits, NEX power
  gating on P-cores, `init_t8015_*`'s chickens, CYC_OVRD's IRQ/FIQ and
  "stay up" fields, ACC_CFG's branch-predictor sleep: exactly the setup
  every secondary gets at boot, so it comes back in the state it booted
  in), the entry cleared, the count incremented, and a jump to the entry
  at EL1 with the MMU off, which is how PSCI's CPU_SUSPEND resume enters
  arm64's `cpu_resume`;
- without the variable nothing is published and every reset takes the
  old path. The build applies m1n1 patches automatically, so its m1n1
  carries this, switched off. (Since the evening of 2026-11-29
  `build-lineage.sh` adds the variable to the payloads by default;
  `CPUIDLE=0` leaves it out.)
Built on the Mac: every C and assembly file compiles (`make build/*.o`
with Homebrew LLVM); the image links on the build machine, which has
cargo for m1n1's Rust part. Not on the A11: XNU's reset path re-applies
far more errata bits (start.s), but m1n1 never set those on any secondary
either, so a resumed core is exactly as a booted one.

**Step 3, the idle state: kernel patch 0026 (compiled, not booted; booted
later the same day, below).**
`cpuidle-apple` on the A11 registers only when m1n1's table is there (so
a build without the switch behaves as today; the A11 also leaves the
WFI-only list, whose s2idle state would freeze the tick and stop the
hrtimer wake alarm). Its second state:
- the finisher invalidates its slot (m1n1 wrote it with the MMU off),
  writes `cpu_resume`'s physical address, cleans it to PoC, sets
  CYC_OVRD[25:24] to the value the core came out of reset with and does
  `dsb; wfi`. That is XNU's idle on this SoC (`cpu_idle()`: a plain WFI;
  it writes force-up only for `wfi=2`, force-down only for S2R in
  `arm64_prepare_for_sleep`, which also toggles HID10.DisHwpGups, bit 0,
  on P-cores, because cores must gate there; idle tolerates a core that
  does not). A core that stays up returns, restores force-up, clears the
  entry and reports it;
- `CPUIDLE_FLAG_TIMER_STOP`: the core's timer is lost with it (XNU
  re-arms its decrementer after a reset, `arm_init_idle_cpu()` ->
  `cpu_idle_exit()`), so the kernel's hrtimer broadcast, on a core that
  stays up, wakes it; `CPUIDLE_FLAG_RCU_IDLE` because `cpu_suspend()`
  does the RCU idle accounting;
- CPU0 has no slot (m1n1 never restarted it; iBoot set it up) and never
  powers down;
- AIC re-quiets the per-core PMC FIQ sources (PMC, uncore PMC) after a
  CPU PM exit, as at bring-up, and sends the core one fast IPI to itself
  (fixed after the first step-4 boot, below: acking the fast IPI there
  lost function-call IPIs); the timer and the software mask state stay;
- off by default (`CPUIDLE_FLAG_OFF`): per core with
  `echo 0 > /sys/devices/system/cpu/cpuN/cpuidle/state1/disable`. (No
  longer: since the evening of 2026-11-29 the state is on from boot, "In
  the build" below.)

**The first test of the path, one power-down at a time.** arm64 cannot
offline a spin-table CPU (no `cpu_die`), so instead of hotplug:
`cpuidle_apple.pwrdn_once=1` makes each core that has state1 enabled
power down once, then disables the state again and logs whether it
powered down and resumed through m1n1 (m1n1's resume count before and
after), CNTV_CTL before and after, and CYC_OVRD. One core, one restart,
woken by the broadcast timer's IPI.

Needs `CONFIG_CPU_IDLE=y` and `CONFIG_ARM_APPLE_CPUIDLE=y`, which
snowcastle's config does not set: the build carries the patch but does
not compile it. (Since the evening of 2026-11-29 snowcastle 0020 sets
both.) A Mac test kernel with both (`android-linux-thermal` at
0026 plus the Mac-test module hack) links; see the test plan below.

**Booted 2026-11-29 (steps 2-4 of the plan below, three DFU boots).**
Payload: the build-machine m1n1 with 0002 (fixed) and 0003,
`x-droid.cpuidle=1`, and the Mac kernel with 0026 and
`CONFIG_CPU_IDLE`/`CONFIG_ARM_APPLE_CPUIDLE`
(`.cache/pw-testboot/Image-cpuidle2.gz`, the device tree as before).
- **Step 2, inert: as expected.** `resume slot 1-5` in dmesg, CYC_OVRD
  out of reset 0 on every core, PWRDN registered and off, the phone as
  before (six cores, persistent `/data`, GPU, Wi-Fi, wake alarm).
- **A lone core never enters the state.** With state1 enabled on CPU5
  only, `usage`, `above` and `below` stayed 0: the kernel's hrtimer
  broadcast (`bc_hrtimer`, the only broadcast device) pins its hrtimer
  to the CPU that arms it (`bc_set_next`, `HRTIMER_MODE_ABS_PINNED`), so
  the only CPU entering a `TIMER_STOP` state always hosts the broadcast
  itself and `___tick_broadcast_oneshot_control` answers busy;
  `cpuidle_enter_state` then falls back to WFI. Enabling CPU0's state1
  as well (plain WFI there, no slot) gives the broadcast a host. For
  the build: enable state1 on CPU0 with the others.
- **Step 3, one power-down per core: every core gates and comes back.**
  `pwrdn_once` on each core (CPU0's state1 on): CPU1 5 of 5, CPU2 2 of
  3, CPU3 3 of 3, CPU4 3 of 3, CPU5 4 of 6 powered down and resumed
  through m1n1 (resume count up by one each); the rest "stayed up in
  WFI" (woken before the hardware gated). So the reset value of the
  WFI-mode field (0) is enough, as XNU's idle suggests; no force-down
  needed, and the P-cores gate despite the prefetcher erratum XNU
  works around for S2R.
- **Step 4, first try: hang within seconds.** State1 on all cores, no
  `pwrdn_once`: the phone stopped dead (adb and serial silent, nothing
  logged). A staged retry (`stage4.sh`: usage to `/dev/kmsg` every 5 s)
  hung at the first stage, CPU1 alone: the rate, not concurrency. The
  cause was 0026's AIC `CPU_PM_EXIT` hook, which acked `IPI_SR`: a core
  that stayed up lost the fast IPI that woke it, and a core that powered
  down loses `IPI_SR` in its reset anyway. `ipi_mux` keeps the IPIs'
  payload in per-CPU bits, so a function-call IPI was never processed
  and its sender spun with the others piling up behind it. In step 3
  only the broadcast timer's IPI woke the cores, whose loss is harmless
  (the local timer is reprogrammed in `tick_broadcast_exit`). Fixed:
  the hook sends the core a fast IPI to itself instead.
- **Step 4 with the fix: stable.** The staged run passed (one E-core,
  all E-cores, a P-core, both P-cores: about 6100 power-downs in five
  minutes, 5-15 per second per idle core), then about 35,000 more over
  the measurements below without a hang.

| 10 minutes, display off, Wi-Fi connected | Average | CPU busy | Top clock E / P |
| --- | --- | --- | --- |
| Build kernel (baseline, above) | 268 mA | | |
| P-cores parked (step 1) | 241 mA | | |
| Test kernel, PWRDN off | 282 mA | 8.5 s | 7.8 s / 7.4 s |
| Test kernel, PWRDN on, all cores | 216 mA | 6.7 s | 6.7 s / 7.5 s |
| Test kernel, PWRDN on (runs 1, 2) | 222, 216 mA | 6.6 s | 5 s / 5 s |

**Idle power-down saves 66 mA (23%) of the display-off floor** against
the same kernel without it, and lands 52 mA under the build. Two earlier
"off" windows read 324-326 mA: they ran back to back in the same 20
minutes of background work (19.7 s busy, 70 s at the top clock of each
cluster), not because of the state; 30-second samples of both modes show
the same load, interrupts and softirqs.

**Soak: an hour with the display on, stable.** 44 cycles over 61
minutes: Settings, Contacts, Gallery, Calculator and Clock each launched
and scrolled (six swipes), the app drawer opened, then a static screen
for 40 s, with Wi-Fi connected and PWRDN on all cores. About 1,070,000
power-downs (180,000-240,000 per core, roughly 60 per second per core,
the P-cores included), no hang, no new kernel warning (only the RCU
expedited stalls at 40 s into boot, there before cpuidle), no GPU
faults or resets, no app crash or ANR. The die zone read 65 C right
after.

**s2idle with the state on: works, 211 mA suspended.** The driver has no
`enter_s2idle`, so s2idle takes the deepest enabled state (PWRDN) with the
tick stopped and the timers running: CPU0 hosts the broadcast timer and
rtc-xdroid-wake's alarm still ends the suspend. Seven suspends in a row
(`echo mem`, woken by rtc1 or Android's alarms), all succeeded, no
warning, Wi-Fi associated through them and passing traffic after. Each
secondary core powered down about once a second while suspended (40-70
times in 50 s), against 5-15 times a second awake.

| s2idle, display off, Wi-Fi connected | Average |
| --- | --- |
| PWRDN on (four suspends, 20-50 s) | 206-212 mA |
| PWRDN off (two suspends, 50 s) | 230, 238 mA |
| For comparison: awake, PWRDN on (above) | 216 mA |

The state saves about 22 mA in s2idle (10%), close to what parking the
P-cluster saved (26 mA): in s2idle the cores were mostly in WFI already,
so the gain is the leakage of the gated cores. Suspended, the phone draws
hardly less than awake and idle with the state on (216 mA): the remaining
~210 mA is outside the CPUs (the display pipe and DSI link kept on, the
SoC and DRAM performance states).

**Tuning: exit latency 90 us, target residency 500 us (measured).**
A test kernel (`Image-cpuidle3.gz`: 0026 plus two test-only parameters,
`pwrdn_residency_us` and `pwrdn_latency_us`, that set the state's values
at run time; not committed) and a small static tool (`wakelat`: a timer
wake-up loop pinned to a core, and periodic wake-ups on a set of cores).
- **Exit latency: 75-83 us.** Traced with `power:cpu_idle` and
  `ipi:ipi_raise` (trace clock `mono`) over 20 s of display-off idle: from
  the wake-up IPI being raised to the core's idle exit, PWRDN took p10 75,
  p50 77, max 83 us on the E-cores (355 wake-ups) and 71-79 us on the
  P-cores (54), against 8 us from WFI. About one PWRDN wake-up in twenty
  took 30-40 us: the core was woken before the hardware gated it. Cores
  gate quickly: even idle stretches under 200 us mostly took the long
  path (7 of 9). From user space (`wakelat lat`, 20 ms timer, CPU1 and
  CPU4) the lateness distributions with and without PWRDN are the same
  apart from rare 130-150 us outliers, because the governor seldom
  picked PWRDN for that load (8-17 of 300 wake-ups).
- **Energy break-even: idle stretches of about 0.2-0.3 ms.** Periodic
  wake-ups (period T, a short loop each) on CPUs 1-5, PWRDN on against
  off, residency set to 100 us so the governor takes PWRDN whenever it
  can, 90 s of `charge_counter` per window, display off:

| Period T | PWRDN on | PWRDN off | Saved |
| --- | --- | --- | --- |
| 0.2 ms | 302, 299 mA | 297, 301 mA | none (break-even) |
| 0.3 ms | 291, 279 mA | 319, 290 mA | 11-28 mA |
| 0.5 ms | 281, 274 mA | 299, 306 mA | 19-32 mA |
| 1 ms | 231, 256 mA | 275, 291 mA | 35-44 mA |
| 2 ms | 222, 220 mA | 286, 279 mA | 59-64 mA |
| 3 ms | 221, 214 mA | 283, 263 mA | 49-62 mA |
| 6 ms (residency 5 ms) | 208 mA | 275, 271 mA | 63-67 mA |
| 10 ms (residency 5 ms) | 220, 213 mA | 281, 262 mA | 49-61 mA |

  With the old 5 ms residency the governor never took PWRDN at T = 3 ms
  (the control rows there matched within about 10 mA: the noise).
- **Real use: neutral.** Residency 5000 against 500 us, alternating:
  display off and idle, 217/217 against 222/221 mA (300 s windows; the
  same 19-23 power-downs a second, sleeps there are long); display on
  with the soak's app cycle, 368/366/367 against 365/373/368 mA (240 s
  windows; 360 against 480 power-downs a second). Under that load 78% of
  power-downs with the 5 ms residency ended before 5 ms ("above"), and
  45% of those with 500 us before 500 us: the menu governor mispredicts
  UI idle a lot, which costs nothing measurable because the break-even
  is so short.

So 0026 now sets `exit_latency` 90 us (the measured maximum plus the
broadcast's own few microseconds) and `target_residency` 500 us (about
twice the break-even, six times the exit latency): no cost in idle or UI
use, and periodic loads of 0.5-5 ms (audio, games, sensors) get the
saving the 5 ms value threw away. CPU latency QoS requests under 90 us
keep a core in WFI.

**In the build (2026-11-29):** snowcastle
patch 0020 sets `CONFIG_CPU_IDLE` and `CONFIG_ARM_APPLE_CPUIDLE`;
`build-lineage.sh` adds the m1n1 variable `x-droid.cpuidle=1` to both
payloads (`CPUIDLE=0` leaves it out, and the cores idle in WFI as
before); 0026 no longer sets `CPUIDLE_FLAG_OFF`, so state1 is on from
boot on all six cores (CPU0's hosts the broadcast). `payload-test.sh`
keeps the build payload's `x-droid.*` variables. The kernel with the
committed 0026 compiles on the Mac without warnings (`W=1`).

**Booted from the build (2026-11-29):** the images copied through iOS,
the build payload booted with nothing written to sysfs. dmesg has
`cpuidle-apple: CPU1..5: resume slot 1..5`, the driver is
`apple_t8015_cpuidle` with the menu governor, state1 is `PWRDN` with
latency 90 and residency 500 on all six cores, and CPUs 1-5 had about
61,000 power-downs at 52 s of uptime (CPU0 none: it hosts the
broadcast timer). Display off, force-discharge, current from
`charge_counter`, 10-minute windows:

| Uptime at the end | Deep idle | Current | Power-downs |
| --- | --- | --- | --- |
| 11 min (right after boot) | on, as built | 226.9 mA | 60/s |
| 22 min | on, as built | 223.5 mA | 58/s |
| 32 min | off (`state1/disable` = 1) | 315.6 mA | 0 |
| 42 min | on, as built | 215.6 mA | 36/s |

92-100 mA less than this boot's one "off" window. That window was not
repeated and is well above the 282 mA of the test boots, so it may be an
outlier: the earlier 66 mA (282 -> 216) stays the figure to quote. The
last "on" window matches the test kernel's 216 mA.

## The P-cluster parked on top of deep idle (2026-11-29)

`x-droid.park=30` (m1n1 0002 powers CPUs 4-5 down before Linux) with the
build's deep idle on CPUs 0-3: Linux on four cores, `resume slot 1-3`,
pmgr-pwrstate logs "Failed to reach power state" for cpu4/cpu5 (parked by
m1n1, as before). Display off, 10 minutes after 11 minutes of uptime:
**236.3 mA**, against 216-224 mA on the build with all six cores in deep
idle. One
window against another boot's, so a small difference cannot be told
apart; there is no sign of a gain from powering the whole P-cluster down,
and it costs two cores.

## SoC fabric and memory performance states (2026-11-29)

**iOS (pinned 16.7.16 kernelcache, `AppleT8015PMGR`, non-PMP path; on the
phone iOS hands these domains to the PMP: the ADT's `perf-domains` mark
SOC and DDR with flag 0x04 = PMP-managed and `pmp` = 1):**
- SOC (fabric): PMGR + `0x68000`, bits 3:0 = index, `0xd` low (state 0),
  `0xc` high (state 1); bit 31 = change pending. DDR: PMGR + `0x6c000`,
  bits 2:0 = index, 4 slowest, 3 middle, 2 fastest. The index is written
  alone (no read-modify-write). `setPerfState` 0xfffffff00626ced4,
  `getPerfStateTableIndex` 0xfffffff00626d6e4 (SOC `0xd - state`, DDR
  `4 - state`), `perfStateChangePending` 0xfffffff00626d5fc,
  `_waitPerfStateChange` 0xfffffff00626d430 (panics after 8 ms).
- Order: the fabric goes high before memory goes to its fastest state
  and comes back down after it; DDR steps through 3 between 4 and 2.
- Per-index tables at `0x68010 + 0x10 * i` and `0x6c008 + 8 * i` carry a
  voltage code (byte 3), applied by the hardware with the index.
- Who asks: media blocks (ISP, AVE, VXD, JPEG, AVD) hold SOC at 1 while
  powered; CLPC's fabric and DCS DVFM follow the P-cluster
  (`*-follows-accp` = 1, floors 0), so both fall to state 0 when idle.
- Same register and encoding for SOC as Orchard's A10 (`0x68000`,
  `0xd`/`0xc`); the A11 adds DDR's own register.

**On the phone (read-only probe module, build boot):** iBoot leaves SOC
at **`0xccc` (high)** and DDR at **`0x333` (middle)**, and nothing changes
them over 10 s (the PMP, booted by pmp_t8015, does not act on its own).
Voltage codes: SOC index `0xc` `0x50`, `0xd` `0x36`; DDR 2 `0x71`, 3
`0x49`, 4 `0x29`. Unlike the A10, which booted low, the A11 boots fast.

**Lowering them (a test module that writes like `setPerfState`: DDR 4
first, then SOC `0xd`; back up SOC first):** both changes complete at
once (DDR has its own pending bit, bit 31 of `0x6c000`, still set right
after the write: poll both). With the states low the phone
took an injected swipe, logged no display error and rendered a screenshot;
the panel itself (scanout underruns), touch, Wi-Fi under load and long use
were not checked. Same boot, display off, 5-minute windows:

| SOC / DDR | Current |
| --- | --- |
| `0xd` / 4 (low) | 214.3 mA |
| `0xc` / 3 (iBoot's) | 231.3 mA |
| `0xd` / 4 (low) | 214.2 mA |
| `0xc` / 3 (iBoot's) | 232.2 mA |

**17-18 mA saved with the display off**, the phone on four cores (park
test boot). The cost is memory bandwidth (about half on the A10); not
measured here. A driver was written (2026-11-29, a
T8015 variant of `drivers/soc/apple/apple-pmgr-misc.c`; compiled, never
booted, and not in this repository: it is kept outside git as
`.cache/pw-testboot/apple-pmgr-misc-t8015-untested.patch`). It is meant
to hold both low when idle and raise them under load, as CLPC does (the
fabric with the P-cluster's frequency or GPU activity, DDR with the
fabric), polling both pending bits. Until it has been booted and
checked, iBoot's fast setting stays; that is the state on 2026-12-07.

## The panel off with the screen: what iOS does (2026-11-29)

Today Android's screen-off turns the layer off (`h10p`, phase-1 patch
0027, part of Android kernel patch 0007: the pipe stops fetching) and the
brightness to 0; the display pipe, the DSI link
and the panel stay powered, and the domains stay on over s2idle (0019).

**iOS (pinned 16.7.16 kernelcache, `AppleSummitLCD`,
`AppleSynopsysMIPIDSI`; the D221 ADT):**
- The panel is `lcd,summit` under `/arm-io/mipi-dsim`
  (`mipi-dsim-1,synopsys`: a Synopsys DesignWare DSI host at
  `0x218400000`, 2 lanes, `power-gates`/`clock-gates` 0x71 = `mipi_dsi`).
  Its supplies and reset are ADT functions:
  - `function-vdd` = SMC-PMU (`smc-pmu`, phandle 0x50) function `pKW4`
    with key `rLDe`, value 0; `function-vci` = the same with key `rLDa`:
    the panel's two rails are SMC keys written through the SMC;
  - `function-reset` = AP GPIO (`/arm-io/gpio`) pin 107 (0x6b), active
    high (argument 1);
  - delays: `power-to-reset-delay` 10 ms (ADT; kext default 25),
    `reset-to-poweroff-delay` and `vdd-to-vci-delay` 0 (kext defaults,
    not in the ADT), `sleepout-to-displayon-delay` (kext default).
- `AppleSummitLCD::_lcdEnable(false)` (earlier notes, GPU-DRIVER.md K3d):
  video off, HS mode off, the DSI interface off
  (`AppleSynopsysMIPIDSIController::enableVideoGated`,
  `enableHighSpeedModeGated`, `enableInterfaceGated`, `_enableDSIM`), reset
  asserted, then the rails cut (vci, then vdd). It never sends the DCS
  sleep commands (0x28, 0x10).
- `_lcdEnable(true)` is the cold start: rails (vdd, vci), reset released
  after `power-to-reset-delay`, the DSI interface on (its PLL computed in
  `_calculateRegisterValues` from the display timing; "MIPI PLL Failed to
  lock" on failure), the panel's init commands (vendor commands such as
  0x15 `B2 AC`, `53 20`), sleep out, `sleepout-to-displayon-delay`,
  display on, then video.

**For Linux, in `h10p` on DPMS off and on:** the off half is fully known
(above). The on half needs two things not derived yet: the DSI host's PLL
and PHY programming for this panel (iBoot does it today; Linux has never
started the link) and the panel's complete init command list. Without
them a panel switched off stays off until the next boot, so no patch is
prepared yet. Next: read `_calculateRegisterValues` and
`enableInterfaceGated` against the DesignWare host's register map (Linux's
`dw-mipi-dsi` knows the core's registers), and capture the init commands
from `AppleSummitLCD` (or dump iBoot's DSI registers at probe and replay
them). Until then the dark screen costs the panel's idle draw plus the
pipe's, part of the 250 mA s2idle floor. (Still open on 2026-12-07: no
later work on it is recorded. With CPU deep idle the suspended floor is
206-212 mA.)

## First boots when the user is back (2026-11-29)

Every step is one DFU boot (`MODE=android-test`, a test payload from
`scripts/host/payload-test.sh`), safest first; each step needs the one
before it.

1. **Park test** (no code change: the build's m1n1 has 0002):
   `scripts/host/payload-test.sh x-droid.park=30`, boot. Expected: Linux
   on CPUs 0-3 only (`nproc` 4), everything else normal. Measure 10
   minutes, display off, force-discharge (`charge_counter`), against the
   build's 268 mA awake / 252 mA autosuspend. The P-cluster powered off
   should take tens of mA off; if it does nothing, power-down is not where
   the floor is, and steps 3-4 lose their point. Needs the m1n1 with the
   fixed 0002 (WFE mode before parking; the first try hung, above).
   Not `x-droid.park=e`: it would take the boot CPU's cluster down.
   **Done 2026-11-29: 241-242 mA against 268 mA, 26 mA saved.**
2. **Resume path, inert:** a build-machine m1n1 with 0003 (the next build
   has it), `x-droid.cpuidle=1`, and a Mac kernel with 0026 and
   `CONFIG_CPU_IDLE`/`CONFIG_ARM_APPLE_CPUIDLE` (built 2026-11-29:
   `.cache/pw-testboot/Image-cpuidle.gz` and `t8015-d221-cpuidle.dtb`,
   the Android tree at 0026 with the Mac-test module hack):
   `scripts/host/payload-test.sh --m1n1 <build m1n1 with 0003> --kernel
   .cache/pw-testboot/Image-cpuidle.gz --dtb
   .cache/pw-testboot/t8015-d221-cpuidle.dtb x-droid.cpuidle=1`. Expected in dmesg:
   `cpuidle-apple: CPUn: resume slot ...` for CPUs 1-5 with CYC_OVRD out
   of reset, state1 present and disabled; the phone behaves as today.
   **Done 2026-11-29: as expected.**
3. **One power-down:** same boot, `echo 1 >
   /sys/module/cpuidle_apple/parameters/pwrdn_once`, then `echo 0 >
   /sys/devices/system/cpu/cpu5/cpuidle/state1/disable` (a P-core first).
   Expected: one log line, "powered down and resumed through m1n1" with
   the resume count up by one. "Stayed up in WFI" means the hardware did
   not gate with the reset value of the field: then try force-down (3), as
   S2R does, in the finisher. If the core never comes back the phone runs
   on five cores and needs a reboot (DFU). Then the same for each other
   core, one at a time. **Done 2026-11-29: every core powers down and
   resumes (17 times); CPU0's state1 must be on too (broadcast host).**
4. **The idle state:** enable state1 on CPUs 1-5 without `pwrdn_once`.
   Expected: `state1/usage` counting, no hangs over an hour of use;
   measure as in 1. Exit latency from `state1/time` and the governor's
   behaviour; tune `target_residency`. **Done 2026-11-29 after a fix
   to 0026 (lost IPIs): stable, 282 -> 216 mA. The hour of use with the
   display on passed too (about a million power-downs), and so did
   s2idle; exit latency 90 us and residency 500 us measured.**
5. **Panel off** (once the cold start is derived, above): DPMS off/on
   cycles with the console open; expected: the panel comes back with the
   same picture, and a lower floor with the screen off. **Not done: the
   cold start is still not derived on 2026-12-07.**

## Plan, by expected gain

(The plan was first written on 2026-11-26 and updated as items were
done. This is what became of each item as of 2026-12-07. Open today: the
firmware's own GPU core power-off in item 2, booting the driver of item
4, and item 5.)

1. **CPU idle**: **done 2026-11-29**, in the build and on from boot, 66 mA
   less with the display off ("CPU deep idle"). It was planned in steps
   that each stand alone:
   1. *Measure the gain first, with no resume code*: m1n1 parks chosen
      secondary cores in its deep sleep (`smp_stop_secondaries(true)`)
      before booting Linux, which then never sees them (kboot drops dead
      CPUs from the device tree). Parking both P-cores shows a whole
      cluster powered down, parking E-cores 1-3 core power-down;
      `current_now` against today's 361 mA. An m1n1 change and one boot.
      *Prepared (2026-11-26)*: m1n1 patch 0002 adds the payload variable
      `x-droid.park=<hex mask of CPU indices>` (CPUs 4 and 5 are the
      P-cores: `30`; E-cores 1-3: `e`), off without it.
      `scripts/host/payload-test.sh --m1n1 FILE x-droid.park=30` builds a
      test copy of the build's payload with it (`MODE=android-test` boots
      it); m1n1 itself is built on the build machine with
      `STEP_KERNEL=0 STEP_INITRAMFS=0 STEP_PAYLOAD=0
      scripts/build/build-bootchain.sh` (its Rust part needs `cargo`). The
      m1n1 changes compile on the Mac; not yet run.
      *Done 2026-11-29*: the P-cores parked, 241-242 mA against 268 mA.
      E-cores were not parked (`park=e` is unsafe).
   2. *A resume path*: each core's IORVBAR pointing at a stub that
      re-applies m1n1's A11 setup (`init_t8015_*`, the CYC_OVRD fields,
      `ACC_CFG` branch-predictor sleep, the fast-IPI setup) and jumps to
      Linux's `cpu_resume`; best done in m1n1 (a per-CPU resume address
      next to its spin table, its reset code kept reserved), so the errata
      bits live in one place. *Done 2026-11-29*: m1n1 patch 0003.
   3. *A power-down idle state* in `cpuidle-apple` for t8015:
      `cpu_pm_enter()`, then `cpu_suspend()` whose finisher toggles
      `HID10.DisHwpGups` on P-cores, sets CYC_OVRD's power-down field to 3
      (IRQ/FIQ left enabled), `dsb; wfi`, and sets it back to 2 if the core
      did not power down. CPU0 first left out. *Done 2026-11-29*: kernel
      patch 0026, but simpler than planned here. The field is set to its
      reset value (0), not 3, and `HID10.DisHwpGups` is not touched: the
      cores gate that way on the phone. CPU0 still never powers down.
   Risks: a locked or wrong IORVBAR loses the core; a missing errata bit
   after reset can corrupt silently; spurious wakes (XNU's T8015 entry
   carries `BROKEN_FRIGGING_SLEEP`); the core's timer and AIC fast-IPI state
   after a reset. Unknown: whether an A11 core's own timer wakes it from
   power-down, and what decides when iOS's hardware gates. (Neither is
   settled: 0026 treats the core's timer as lost and wakes the core
   through the kernel's broadcast timer. The hour's soak with it showed
   no hang.)
2. **The GPU off when idle**: **done 2026-11-28** (phase-1 0070/0071,
   about 35 mA, "GPU idle power"). Open: the firmware's own 40 ms core
   power-off, iOS's way (its init-data fields are not found).
3. **System suspend**: **works end to end since 2026-11-29** (Wi-Fi D3 and
   WoWLAN, the wake alarm 0025, snowcastle 0019), on request only: Android
   does not autosuspend by default. The s2idle floor was about 250 mA and
   is 206-212 mA with item 1; the rest of the gain has to come from items
   4 and 5.
4. **The memory and SoC performance state**: derived and measured
   (2026-11-29, above): 17-18 mA with both low, set by hand from a test
   module. **Open:** a kernel driver (a T8015 variant of
   `drivers/soc/apple/apple-pmgr-misc.c`) has been written and compiled
   but never booted, and is not in this repository.
5. **The panel off with the screen**: **open.** The display pipe and DSI
   link stay on while the backlight is off (the panel's power-off
   sequence is known, its cold start is not).
