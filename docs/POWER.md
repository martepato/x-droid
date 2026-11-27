# Power on the iPhone X (Android)

**Status (2026-11-26):** measured, not fixed; how iOS idles the cores is
established (below). Left unplugged for a day with
the display off, the phone ran warm and lost most of its charge.

## Measurements

From the battery (`/sys/class/power_supply/macsmc-battery`), display off
(backlight 0, display pipe inactive), 20 s averages:

| State | Current | Power |
|---|---|---|
| Idle, display off | 361 mA at 3.67 V | 1.32 W |
| Bluetooth off as well | 357 mA | 1.31 W |

At 1.3 W the iPhone X's battery (about 10 Wh) lasts roughly 7-8 hours; a
sleeping iPhone draws a few tens of mA.

What the 16-hour idle showed:
- CPU load 0.17; the efficiency cores spent 99% of the time at 300 MHz
  (`cpufreq/stats/time_in_state`): frequency scaling works.
- **No CPU idle states.** `CONFIG_CPU_IDLE` is off and there is no
  cpuidle driver: an idle core only executes WFI. m1n1 sets the A11's
  `SYS_IMP_APL_CYC_OVRD` WFI mode to 2 with retention (`chickens.c`,
  `features_a11`, `SLEEP_CLUSTER`); whether that powers a waiting core down
  is not established. The device tree's top CPU states are commented out
  "until CPU deep sleep is implemented".
- **No system suspend.** `suspend_stats` shows no attempt at all:
  mainline/generic's `suspend_blocker` service holds a wakelock, so Android
  never writes `/sys/power/state` (s2idle is offered).
- **The GPU stays powered**: Fender performance state 1 with the firmware
  running, whether or not there is work (`kernel/powervr-t8015`).
- **No SoC or memory performance state** is set (PMGR has only its
  power-domain driver); on the A10 Orchard found Linux left both low, but
  the A11's register is not known.
- Wake-ups: about 630 timer interrupts a second over six cores (HZ=1000,
  NO_HZ_IDLE), and scheduler IPIs from user space waking threads on other
  cores; neither is unusual for an idle Android.
- Bluetooth's app crashes now and then (no Bluetooth hardware driver);
  turning Bluetooth off changed nothing measurable.

With the DCSD cable plugged in, the phone's USB re-enumerated every 6-12 s
(the host reset the connection about 6 s after adbd connected, with the
Mac's adb stopped too). Each reconnect made Android post "Charging this
device via USB" with a sound (the media decoder) and the vibration motor,
and SystemUI animated. That is the cable or its port, not the idle drain:
unplugged, the USB controller reads `not attached`.

## How iOS idles the A11's cores (2026-11-26)

From Apple's open-source XNU (xnu-6153.141.1, xnu-7195.141.2, xnu-12377.1.9),
m1n1 at our pin, Asahi's kernel and Orchard's tree; the A11-specific chip
headers (T8015.h, H10.h) were never published:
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

## Plan, by expected gain

1. **CPU idle**, in steps that each stand alone:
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
   2. *A resume path*: each core's IORVBAR pointing at a stub that
      re-applies m1n1's A11 setup (`init_t8015_*`, the CYC_OVRD fields,
      `ACC_CFG` branch-predictor sleep, the fast-IPI setup) and jumps to
      Linux's `cpu_resume`; best done in m1n1 (a per-CPU resume address
      next to its spin table, its reset code kept reserved), so the errata
      bits live in one place.
   3. *A power-down idle state* in `cpuidle-apple` for t8015:
      `cpu_pm_enter()`, then `cpu_suspend()` whose finisher toggles
      `HID10.DisHwpGups` on P-cores, sets CYC_OVRD's power-down field to 3
      (IRQ/FIQ left enabled), `dsb; wfi`, and sets it back to 2 if the core
      did not power down. CPU0 first left out.
   Risks: a locked or wrong IORVBAR loses the core; a missing errata bit
   after reset can corrupt silently; spurious wakes (XNU's T8015 entry
   carries `BROKEN_FRIGGING_SLEEP`); the core's timer and AIC fast-IPI state
   after a reset. Unknown: whether an A11 core's own timer wakes it from
   power-down, and what decides when iOS's hardware gates.
2. **The GPU off when idle**: Fender state 0 after a short idle, back up
   before the next job (Orchard's notes: the A10 firmware still answers in
   state 0). A driver change, like devfreq (phase-1 patch 0054).
3. **System suspend**: once the drivers survive it and a wake source works
   (the power button), drop `suspend_blocker` on D221.
4. **The memory and SoC performance state**: from iOS's PMGR driver.
