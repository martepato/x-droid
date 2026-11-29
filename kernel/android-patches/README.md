# Android patches for the kernel

Applied in order by `scripts/build/build-lineage.sh` on top of the kernel
commit pinned in `pins.env` (`ANDROID_LINUX_COMMIT`, OrchardLinux's tree).
0001-0004 are the patches the snowcastle device tree asks for; they are kept
here instead of downloaded because the upstream copies track a different
mainline and do not apply as-is. 0005-0010 and 0013-0024 are ours, for
Orchard's 7.3 tree; 0011 and 0012 are Orchard patches newer than our pin
(Wi-Fi, `docs/WIFI.md`).

| Patch | Why Android needs it | Source |
| --- | --- | --- |
| 0001 usb gadget uevent | USB (adb) state reporting to userspace | AOSP `kernel/common-patches`, `android-mainline`, at `95c6537fa2f9`; rebased by us onto Orchard's tree (see the note in the patch) |
| 0002 memfd-ashmem shim | Graphics buffers on the framebuffer path | same source, unchanged |
| 0003 shmem ioctl handler | same | same source, rebased by us onto 7.2+ (see the note in the patch) |
| 0004 selinux permissive | `androidboot.selinux=permissive` during bring-up | LineageOS `android_kernel_virt_virtio` `a723c1431987` |
| 0005 keep PID 1's fs state | Without it boot hangs at `wait_for_coldboot_done`, see below | ours |
| 0006 touch firmware from a work item | Without it touch fails after a 60 s stall in first-stage init, see below | ours, for Orchard's `apple_hidspi_ts` |
| 0007 KMS driver for the A11 display pipe | Replaces simpledrm: Android's framebuffer path runs on its fbdev (full panel, 1125x2436), and later the DRM composer stack on its page flips | ours: `drivers/gpu/drm/h10p`, the same source as phase 1's `kernel/phase1-patches/0024`-`0031`, `0042` (iBoot's ColorManager bypassed: without it every pixel was sRGB-encoded twice, pale colours under Android until 2026-11-25; with it, colours seen right on the panel under Android the same day) and `0045` (`docs/GPU-DRIVER.md` K3d), plus the display-pipe node in `t8015.dtsi`; enabled by `CONFIG_DRM_APPLE_H10P` in snowcastle's `x-droid.config` |
| 0008 the A11 GPU's device-tree nodes | The GPU node (`apple,t8015-gpu`) and its coprocessor's mailbox for the A11 GPU driver, the external module `powervr-t8015` (`kernel/powervr-t8015`, built and loaded by snowcastle patch 0004) | ours: the nodes of phase 1's `kernel/phase1-patches/0001` and `0009`, without the boot-test node |
| 0009 the GPU's performance-state table | An empty `operating-points-v2` table on the GPU node and a `gpu` alias: m1n1 fills the table at boot from the Apple device tree's `sgx` `perf-states` (`kboot_gpu.c`, `dt_set_gpu_pstates()`), so the driver knows the GPU's performance states (phase-1 patch 0052, `apple_perf_state`). | ours |
| 0010 log charger events | A DCSD cable sometimes leaves the SMC sending three charger events every 6 s (charger online, battery charging) until it is replugged. The driver logs each SMC power event with CHIS, CHNC, AC-i, AC-n and B0AC, at most 20 lines a minute, so the next cycle shows what the SMC reports. See `docs/POWER.md` | ours |
| 0011 T8015 DART | Wi-Fi: the DART in front of the Wi-Fi's PCIe port (`dart-apcie3`, `apple,t8015-dart`) was driven with the S5L8960X register layout, so `translation setup for streams 1 failed: -5` in every boot and all Wi-Fi DMA blocked. Gives it its own hardware data, the T8020-like layout of iOS's `AppleT8015DART`, and the reload path the H9P PCIe driver calls for the port. See `docs/WIFI.md` | OrchardLinux/orchard `kernel/patches/drivers/iommu/0016` (Orchard commit `b1dada0`, PR #251, from iPhOmarchy, by Dugs), unchanged; tested there on the iPhone 8 Plus only |
| 0012 brcmfmac BCM4357 | Wi-Fi: brcmfmac did not know the chip (`14e4:440a`). Chip ID 0x4357, RAM base 0x170000, the random seed, firmware `brcmfmac4357-pcie`, and no OTP read (reading the OTP shadow resets the SoC) | OrchardLinux/orchard `kernel/patches/drivers/wifi/0019` (Orchard commit `26291fa`, PR #252, by Dugs), unchanged |
| 0013 Wi-Fi module name and `wifi0` alias | Wi-Fi: `brcm,board-type = "apple,herculesk"` (the ADT's module) so brcmfmac asks for `brcm/brcmfmac4357-pcie.apple,herculesk.*`, and the alias m1n1 needs to pass the MAC address and the unit's calibration | ours, as Orchard's D21 change |
| 0014 Bluetooth on uart1 | Bluetooth: `serial1` (ADT uart1) in `t8015.dtsi`; for the D221 its pins, RTS/CTS, the `hci_bcm` serdev child at 3 Mbit/s (BT_REG_ON SMC GPIO 9, BT_WAKE AP GPIO 2) and the `bluetooth0` alias m1n1 needs for the device address and calibration. RX/CTS pins are inferred. See `docs/BLUETOOTH.md` | ours |
| 0015 btbcm: BCM4357B1 default address | Bluetooth: Apple's BCM4357B1 Patchram sets 43:47:B1:00:1F:AC; marked invalid, `hci_bcm` takes the unit's address from the device tree instead | ours |
| 0016 thermal zones on the SMC's sensors | Thermal protection: nothing throttled, and a dEQP run heated the battery to 54 C until the phone reset. Two zones on macsmc-hwmon's sensors in `t8015-x.dtsi`: `battery-thermal` (TG0B: passive 40 C on both CPU clusters and the GPU, hot 45 and 48 C for the thermal HAL, critical 50 C) and `soc-thermal` (TP4d, the board sensor next to the AP: passive 65 C on the performance cluster and the GPU); `#cooling-cells` on the CPU and GPU nodes. Needs the thermal options in snowcastle's `x-droid.config` (snowcastle 0016) and the GPU's cooling device (phase-1 0058). Values from iOS's thermalmonitord policy and our measurements, see `docs/POWER.md` | ours |
| 0017 the A11's die temperature sensors | Thermal: a real SoC zone. `drivers/thermal/apple_t8015_thermal.c` reads the seven die sensors of the Apple device tree (`tempsensor,t8015`: four in the PMGR at `0x2320bc000`, three in the CPU complex at `0x208eb0000`) as iOS's AppleT8015TempSensor does: the low 16 bits of each `readBK` register, in 1/64 C, the sensors running as iBoot left them. hwmon channels and thermal sensors 0-6, sensor 7 the hottest. The `die-thermal` zone (`t8015-x.dtsi`) on sensor 7, averaged over four polls (the hottest reading jumps 3-11 C between polls, which made step_wise flip between states 1 and 2 on the phone): passive at 75 C (iOS thermalmonitord holds 80 with a PI controller) on both CPU clusters and the GPU, polled every 250 ms (100 ms while throttling): six busy CPU loops took the die from 48 to 115-125 C (the hardware SOCHOT level) in 15 s, which the battery and board zones see minutes later. No critical trip (the hardware alarms and SOCHOT are the backstop). Needs `CONFIG_APPLE_T8015_THERMAL` (snowcastle 0018). See `docs/POWER.md` | ours |
| 0018 macsmc-input: the waking power button press | Suspend: the driver dropped the power button press that wakes the system (a desktop would take it for a shutdown request); Android needs it to turn the screen on, or the still-asleep framework suspends again at once. `macsmc_input.report_wake_press` (default on) reports it | ours |
| 0019 domains kept on over s2idle | Suspend: at system suspend genpd cuts every power domain whose devices count as suspended, which includes devices without PM callbacks. On the A11 that would cut the SMC (power button wake, battery), the PMP, the display pipe (iBoot's state, which the driver cannot rebuild), the serial console, Bluetooth's UART, i2c3 and the USB device controller. They are always on at runtime today; `apple,always-on` keeps them on over s2idle too. The GPU (`ps_gfx`) handles system sleep itself (phase-1 0070) | ours |
| 0020 a trend step_wise can follow | Thermal: on the build with 0017 the averaged die zone crossed 75 C at once under three busy CPU loops, but step_wise only alternated the clusters between cooling states 1 and 2 while the die climbed to 90 C in 7 s: its trend (this poll against the last) still flipped. `apple_t8015_thermal` now reports the trend itself: the average against the one five polls earlier, falling only on a drop of more than 1 C, rising on any rise or while the die stays more than 3 C above the trip, so step_wise throttles harder until the die is back near its trip. See `docs/POWER.md` | ours |
| 0021 brcmfmac: in-band deep sleep for the BCM4357 | Suspend: every system suspend failed while Wi-Fi was loaded, because the firmware never acknowledged brcmfmac's D3 request (written to the shared-memory mailbox, which it does not read). Apple's firmware acts on D3_INFORM only with its in-band deep sleep protocol on. As iOS's AppleBCMWLANBusInterfacePCIe does when the firmware advertises it (shared flag 0x40000000): the host capabilities word at shared+0x54 (0x3407: version 7, host ready, no out-of-band and in-band device wake), mailbox data as messages on the control rings (H2D type 0x23, D2H 0x24, new `rx_mb_data` bus op), deep sleep requests left unanswered (the device stays awake), and on resume D0_INFORM, host ready on doorbell 1 and a wait for HOST_SLEEP_EXIT_ACK. D3 ACK in 3 ms; s2idle with Wi-Fi loaded, hot resume, same netdev, Android keeps Wi-Fi on. BCM4357 only. See `docs/WIFI.md` | ours, derived from iOS 16.7.16's AppleBCMWLANBusInterfacePCIe and the firmware |
| 0022 brcmfmac: runtime deep sleep for the BCM4357 | Power: 0021 left the firmware's deep sleep requests unanswered, so the chip never slept while the host was up. Now answered as iOS does: after DS_ACK the device gets nothing but a device wake request (0x40) until its exit (0x4), which the host confirms with DS_ACTIVE (0x20, without it the firmware never asks again). Every ring post is bracketed by new `hold_awake`/`release_awake` bus ops: process context (ioctls until their response, TX work, flow rings, suspend) wakes and waits (1-3 ms); the interrupt thread never waits and refills its buffers after a device-initiated exit; a request seen while held is answered by the last holder. 500 ms timeout, one more doorbell, then -EIO. `deep_sleep` in the PCI device's sysfs directory shows state and counters. On the phone: asleep through every idle minute, scans and s2idle (3/3, from deep sleep) fine; battery current unchanged while not associated (284 vs 285 mA). See `docs/WIFI.md` | ours, from iOS 16.7.16's AppleBCMWLANBusInterfacePCIe |
| 0023 PMGR: apple,active-wakeup on ps_pcie | Wake on WLAN: genpd powered the PCIe domain off in every s2idle, so a Wi-Fi device kept running to wake the system sat below a dead root complex and the phone reset. `apple,active-wakeup` sets `GENPD_FLAG_ACTIVE_WAKEUP` (`pmgr-pwrstate.c`); `ps_pcie` has it (`t8015-pmgr.dtsi`), so it stays on while a device below it is armed for wakeup, and goes off as before otherwise. Needed by 0024 | ours |
| 0024 brcmfmac: wake on WLAN for the BCM4357 | Suspend: Apple's firmware has no `wowl` iovar, so no WoWLAN was advertised and cfg80211 disconnected at every suspend. As iOS keeps the chip associated in power save with filters: WoWLAN "any" advertised and on by default; on suspend PM_MAX, keepalive, a unicast-only packet filter; the device stays in D0 as a wakeup device (0023 keeps the domain on); its MSI cannot be a wake IRQ, so it is `IRQF_NO_SUSPEND` and while asleep the interrupt thread answers deep sleep handshakes and wakes the system for anything else. Woken by ping 3/3 in 0.13-0.37 s, link kept, suspended current unchanged. See `docs/WIFI.md` | ours, modelled on iOS 16.7.16's AppleBCMWLANCore |
| 0025 an hrtimer wake alarm | Standby: Android's alarms wake a suspended system through the alarm of a wakeup-capable RTC, and the A11's (`rtc-apple-pmic`) has none in Linux. `rtc-xdroid-wake` (a module, so the PMU's RTC stays rtc0; A11 only) is an RTC whose alarm is an hrtimer reporting a hard wakeup: without a cpuidle driver the timers keep running in s2idle. On the phone (out-of-tree build): alarmtimer took it, `wakealarm` woke s2idle on time, and in autosuspend it woke the phone for Android's alarms (12 times in 11 minutes). Stops working once s2idle freezes the tick; the PMU's alarm (`NUB.APWakeupTime`) is the real replacement. Loaded by snowcastle 0019 | ours |
| 0026 core power-down on the A11 | CPU deep idle: with m1n1 patch 0003's resume table (payload variable `x-droid.cpuidle=1`), `cpuidle-apple` gives the A11 a power-down state: cpu_resume's address in the core's slot, CYC_OVRD's power-down field back to its reset value (XNU's idle: a plain WFI), the timer stopped (hrtimer broadcast), CPU0 left out; a core that stays up returns. On from boot on all six cores (CPU0's, plain WFI, hosts the broadcast; per core in sysfs, or `cpuidle_apple.pwrdn_once=1` for one logged power-down per enabled core). Exit latency 90 us, target residency 500 us, both measured. Without the table the A11 gets no cpuidle driver, as before. AIC re-quiets per-core FIQ sources after a CPU PM exit and replays the waking fast IPI with a self-IPI. Needs `CONFIG_CPU_IDLE`, `CONFIG_ARM_APPLE_CPUIDLE` (snowcastle 0020). Booted in test kernels: 282 -> 216 mA display off, an hour of use and s2idle without a hang. See `docs/POWER.md` | ours |

When `ANDROID_LINUX_COMMIT` moves, re-check that all of them still apply
(OrchardLinux/linux's newer main has 0012 as `837d69f`, and per Orchard
PR #251 probably 0011 too: drop what the new base already has).

## 0005: PID 1's filesystem state

7.3 contains Christian Brauner's "fs,kthread: start all kthreads in nullfs"
series. When PID 1 unshares its `fs_struct`, the kernel prints
`VFS: Pid 1 stopped sharing filesystem state` and points the shared state
(`userspace_init_fs`) at an empty nullfs (`validate_fs_switch()` in
`fs/fs_struct.c`).

Android's init does that unshare in `SetupMountNamespaces()`, after it has
started its property service thread. That thread shares the same state, so
it loses its root too. From then on libselinux cannot open
`/sys/fs/selinux/access`, and every property set is refused with
`SELinux permission check failed`, including init's own, permissive mode or
not (libselinux only forgives EINVAL there, this is ENOENT). ueventd's
`ro.cold_boot_done` is refused as well, so init waits forever at
`wait_for_coldboot_done`. Seen on the phone on 2026-11-16 (18:06 boot).

The patch keeps the warning and drops the reset, which is the behaviour of
kernels before the series. That also keeps usermodehelper calls
(`kernel.modprobe`) and coredump pipes working after init's unshare.
Upstream discussion: [v3 02/26](https://lkml.iu.edu/hypermail/linux/kernel/2603.1/07937.html),
[cover letter](https://lkml.iu.edu/2603.1/07931.html).

## 0006: touch firmware

The touch driver used to load its firmware inside probe. On Android the
module is loaded by first-stage init (`generic_init`) from its uevent loop,
and the firmware arrives through the sysfs fallback that the same loop
serves. Module loading waits for probe, so init waited on itself until the
60 s fallback timeout, and probe failed with -110. The patch moves the upload,
IRQ enable and input registration to a work item.
