# Power on the iPhone X (Android)

**Status (2026-11-26):** measured, not fixed. Left unplugged for a day with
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

## Plan, by expected gain

1. **CPU idle**: find how iOS puts the A11's cores to sleep (the WFI mode
   and retention bits, cluster power-down; m1n1's `deep_wfi()` in `smp.c`
   for the other chips) and add idle states. Largest expected gain; needs
   kernel work and reboots to test.
2. **The GPU off when idle**: Fender state 0 after a short idle, back up
   before the next job (Orchard's notes: the A10 firmware still answers in
   state 0). A driver change, like devfreq (phase-1 patch 0054).
3. **System suspend**: once the drivers survive it and a wake source works
   (the power button), drop `suspend_blocker` on D221.
4. **The memory and SoC performance state**: from iOS's PMGR driver.
