# Persistent userdata for Android, with iOS kept

**Status (2026-12-07):** persistent userdata works on the phone and in
the build, since 2026-11-29. `/data` is an ext4 file system in a 16 GiB
`userdata.img` in its own APFS volume ("Android"), mapped through
dm-linear after checks at every boot. Linux never writes APFS, and tmpfs
is the fallback. It is opt-in: a build with `USERDATA=apfs_extents` mounts
it by itself, the default build keeps `/data` in RAM. Test sessions 0 to 5
all passed: files, a setting and the saved Wi-Fi network survived a
reboot, and iOS's `fsck_apfs` was clean after Android's writes
([Implementation and test sessions](#implementation-and-test-sessions)).
Not done: the write test with a forced reset, the optional comparison of
extent lists between boots, `/metadata` and `/cache` (still tmpfs), a fix
for generic_init's `imgs` mode, and repartitioning (option 3). The
sections before the last one are the evaluation, recommendation and plan
of 2026-11-28, kept as written, with notes where the outcome differs.

## The problem

(The state on 2026-11-28. It is still what a default build does; with
`USERDATA=apfs_extents` `/data` is on the image, and only `/cache` and
`/metadata` are tmpfs.)

With the APFS scheme (`docs/ANDROID-BUILD.md`), Android's images are files
in iOS's preboot volume, loop-mounted read-only through `apfs.ko`, and `/data`,
`/cache` and `/metadata` are tmpfs (`androidboot.mount_userdata=tmpfs`).
Everything Android writes is lost at reboot. That RAM is also missing
elsewhere. The phone, read over adb on 2026-11-28:

| | |
| --- | --- |
| `/data` (tmpfs) | 1.3 GB, 1.0 GB used, 248 MB free (82 %) |
| RAM | 2.8 GB total, 300 MB available, with tmpfs `/data` holding about 1 GB of it |
| NVMe | `nvme0n1` 64 GB, 4 KiB logical blocks, one partition `nvme0n1p1` (the APFS container) from 4 KiB block 6 to the end; namespaces `nvme0n2`-`n8` of 4 KiB to 16 MiB (firmware's own: syscfg and the like) |
| APFS container | 60 GB, 17 GB used, 43 GB free (statfs of the preboot mount, container-wide) |
| Preboot volume | APFS volume 5, mounted read-only by `generic_init`; `android/` holds `system.img` (1.8 GB), `vendor.img`, `vendor_dlkm.img`, `firmware/` |
| Kernel | 7.3-rc1 with **16 KiB pages**; ext4 (with `EXT4_FS_SECURITY`), f2fs (without `F2FS_FS_SECURITY`), `QUOTA`/`QFMT_V2`, device-mapper (`BLK_DEV_DM`, linear built in, `DM_CRYPT`, `DM_VERITY`), loop |
| Android | `ro.crypto.state=unsupported` (no FBE), SELinux permissive; `dmctl`, `losetup`, `mke2fs`, `e2fsck`, `make_f2fs` on the system image |

Android's needs for `/data`: ext4 or f2fs with SELinux labels in xattrs
(ext4 here, because f2fs is built without `F2FS_FS_SECURITY`), quota for
installd's storage statistics (ext4 `quota`, project quota), discard
optional. Encryption (FBE, metadata encryption) can stay off as it is
today; this userdebug build already runs without it. No casefolding
(`CONFIG_UNICODE` is off; storage goes through FUSE as now). `/metadata`
can stay tmpfs at first: it holds checkpoint and staged-APEX state that
may be lost.

## What the existing code does

- **snowcastle** offers two schemes: `apfs` (images in APFS, userdata in
  RAM, "the existing APFS support on Linux is not capable of writing yet")
  and `normal` (GPT partitions named `system`, `vendor`, `metadata`,
  `userdata`, after shrinking the APFS container with HoolockLinux's
  tools). `fstab.normal` mounts `userdata` as ext4 or f2fs with `quota`,
  no encryption flags.
- **generic_init** (`device/mainline/generic`, `mount_handler.cpp`) knows
  four `androidboot.mount_userdata` modes: `std_parts` (GPT names), `imgs`
  (`userdata.img`, `metadata.img`, `cache.img` in the android directory,
  loop-mounted), `bind_mount_dir` and `tmpfs`. **`imgs` does not work on
  APFS as written:** `ParseApfsBlockDevice()` always sets `rw = false`, so
  the userdata image would get a read-only loop device and a read-only
  `/data`; and userdata images are tried with the *system* filesystem list
  (ext4, erofs, squashfs), so an f2fs image would not mount at all. A
  writable APFS mount would also need the `readwrite` mount option, which
  nothing passes. (Since 2026-11-29 our patch 0002 adds a fifth mode,
  `apfs_extents`. `imgs` is as described here, not fixed.)
- **linux-apfs-rw** (`APFS_COMMIT` in `pins.env`, 2026-11-10, "Actually
  sync to disk on transaction commit") has write support behind the
  `readwrite` mount option. Its README: experimental, "a real risk of data
  corruption", and "this may corrupt your container, especially if your
  kernel doesn't use 4 KiB pages". Ours uses 16 KiB pages; the module
  warns "your system's page size (16384) is untested for writes". The
  fixes of the last weeks (lost syncs, leaked buffers, xattr and tail
  bugs) show the write path is still being debugged. File writes are
  copy-on-write: every overwritten block gets a newly allocated block, the
  file's extent records are rewritten and the old block freed
  (`apfs_write_begin`, `apfs_dstream_get_new_block`). `bmap` is left out
  on purpose ("to avoid issues with CoW on swapfiles"), but `fiemap` works
  (block by block through `apfs_get_block`), read-only included. A
  read-only container never writes, not even the block-0 superblock copy
  at unmount (`apfs_make_super_copy` returns early).
- **Project Sandcastle** (Corellium, A10, Android 10) kept a `nand` file
  (a partitioned disk image) in an extra APFS volume that its setup
  created, searched volumes 15 down to 2 for it, loop-mounted it
  read-only, and kept `/data`, `/cache` and `/metadata` in tmpfs
  (`sandcastle-aosp.diff`, `fstab.ranchu.arm`). It never had persistent
  userdata either. Its extra volume coexisted with iOS.
- **Asahi Linux** on Apple Silicon never writes APFS. macOS's own tools
  shrink the container (an operation Apple supports there) and Linux gets
  plain GPT partitions.
- **HoolockLinux** documents internal storage for **A11 only**:
  `resize_apfs disk0s1 <bytes>` (Apple's own container resize, run on
  jailbroken iOS, which freezes the file system while it runs; on iOS 16
  it cannot run from a ramdisk on A10/A11, because SEP firmware and
  "gigalocker" initialization are needed), then `gdisk /dev/disk0`:
  delete the APFS partition, recreate it at the same start (block 6) with
  a smaller end and type `AF0A`, add Linux partitions, write. Their docs
  do not say whether iOS still boots afterwards, or what an iOS update or
  restore does to the extra partitions.
- **iOS dual-boot guides** (checkm8 era) add whole iOS installs as extra
  volumes in the same container (`newfs_apfs -A -v SystemB /dev/disk0s1`),
  and palera1n's rootful mode creates a "fakefs" volume the same way.
  iOS tolerates extra volumes in its container; that much is well tested.

## Options

### 1. A writable image file in APFS, written through `apfs.ko`

`userdata.img` (ext4) in an APFS volume, loop-mounted read-write, with
the volume mounted `readwrite`.

- **Feasibility:** small code change (generic_init: `readwrite` option,
  `rw = true`, the filesystem list). Works in principle.
- **Risk to iOS booting: high.** Every 4 KiB write to `/data` becomes an
  APFS transaction: block allocation in the container's space manager,
  extent B-tree updates, object map and checkpoint writes. These
  structures belong to the **container**, shared by every volume
  including iOS's System, Data and Preboot, so a separate volume does not
  contain a bug. One bad transaction can leave iOS unbootable, and the
  only repair is a DFU restore, which also takes the phone off iOS 16.1.1
  (no longer signed) onto the newest iOS 16.7.x. On top of that: 16 KiB
  pages are untested for writes, and if the image lives in preboot, it is
  the volume iBoot boots iOS from (`ANDROID-BUILD.md` already ruled out
  writing the images this way for that reason).
- **Data loss risk: high.** Crash consistency depends on the module's
  transaction code (its "actually sync" fix is two weeks old), and every
  DFU entry from Android is a forced reset.
- **Performance:** random writes fragment the file into single-block
  extents (copy-on-write, no in-place path), so the catalog grows without
  bound.
- **Verdict: no.**

### 1b. A pre-allocated image file whose blocks Linux writes directly (recommended)

iOS creates a fully allocated file once (for example 16 GiB). Linux never
writes APFS: at each boot, `generic_init` mounts the volume **read-only**
(as it does today), asks the apfs module for the file's physical extents
(`FS_IOC_FIEMAP`), checks them, and builds a device-mapper `linear`
device over exactly those ranges of `nvme0n1p1`. `/data` is an ordinary
ext4 file system on `/dev/block/mapper/userdata`. Writes change the
contents of blocks that the file already owns. APFS metadata never
changes: the file's size, extents and timestamps stay the same, and APFS
has no checksums on file data, so iOS and `fsck_apfs` see nothing to
complain about.

Android itself does the same thing: `libfiemap` (Dynamic System Updates,
Virtual A/B) maps image files on `/data` through dm-linear from their
fiemap extents. Android's `uncrypt` block map works the same way. The
difference is that libfiemap pins the file through the host file system,
which we cannot do in APFS from Linux. Here the guarantee is that nobody
else writes the file, plus a check at every boot.

Why it is safe for the container: APFS moves a file's blocks only when
the file is written, truncated, deleted or cloned-and-written. iOS has
no online defragmentation, and snapshots and space reclamation leave
allocated blocks alone. iOS and Linux never run at the same time.
Whatever iOS did to the file while it ran, Linux sees at its next boot,
because it reads the extents fresh from the read-only mount. If the file
is gone, changed size or moved, the checks fail, nothing is mapped, and
Android falls back to tmpfs. The one way to corrupt APFS would be Linux
writing to blocks the file no longer owns, and the per-boot check is
there to stop that. Blocks shared with a snapshot or clone are harmless:
the other copy's contents change, but APFS's metadata does not.

Checks before mapping (all must pass, otherwise tmpfs and a loud log
line):

1. The file exists, is a regular file, is not compressed, and its size
   is a multiple of 4 KiB.
2. Fiemap covers the whole size with no holes; no extent is flagged
   `UNKNOWN`, `DELALLOC`, `ENCODED`, `UNWRITTEN` or `NOT_ALIGNED`; every
   extent lies inside `nvme0n1p1`; extents do not overlap.
3. The mapped device carries the expected ext4 superblock (magic, and a
   UUID matching `userdata.uuid` next to the image), read before
   anything is mounted.
4. Optional hardening: the extent list from the last boot is kept inside
   the ext4 file system and compared, so any change is caught even when
   the superblock happens to match.

`formattable` must never be set on this entry: if a mapping were wrong,
an automatic format would wipe whatever the blocks really hold.

- **Which volume.** The Data volume is out: its metadata is encrypted
  with keys Linux does not have, so Linux cannot read its catalog to
  check the extents, and an unchecked mapping is exactly the risk above.
  The System volume is sealed and read-only. Preboot works today (Linux
  reads it, plaintext), but it is the volume iBoot boots from, and
  **its `android` folder has vanished twice** (by 2026-11-22 and again by
  2026-11-25, `docs/TOUCH.md`) for reasons nobody has found. With the
  per-boot checks that would cost Android's data, not iOS's container,
  but userdata should not live where iOS or the jailbreak tidies up.
  Best: **a new APFS volume** created once from jailbroken iOS
  (`newfs_apfs -A -v Android /dev/disk0s1`, no `-E`), as Sandcastle and
  the dual-boot guides did. iOS does not mount it at boot and never
  touches the file. It shares the container's free space (43 GB), and
  `apfs_deletefs` on iOS removes it cleanly. It must turn out
  unencrypted, meaning Linux can list it and read a file that iOS wrote
  into it byte for byte; otherwise this volume is out too and preboot
  is the fallback. (Done on 2026-11-29, sessions 1 and 2: the volume
  exists and Linux reads it unencrypted. Two details differ: on iOS 16
  `newfs_apfs -A` takes `/dev/disk1`, and there is no `apfs_deletefs`,
  so the undo is `xd-ios-file delete-volume`.)
- **Risk to iOS booting: low.** iOS sees one extra volume (well tested)
  and one large file whose contents change. Linux's only APFS access is
  the read-only mount it already does at every boot. What remains is a
  bug in our own extent check, which the staged tests below are meant to
  catch before any real data goes in.
- **Data loss risk (Android's data): moderate, bounded.** ext4's journal
  covers forced resets (every DFU entry from Android is one; `adb reboot`
  first, as now, flushes cleanly). Android's data is lost if iOS deletes
  or rewrites the file; the check then refuses and Android starts on
  tmpfs instead of on wrong blocks. Back up `/data` with
  `adb exec-out dd if=/dev/block/mapper/userdata` when it matters.
- **Effort:** a `generic_init` patch (about 200 lines of C++: fiemap,
  checks, a `DmTable` of `DmTargetLinear` through libdm, which generic_init
  already links for loop devices) as a new mode such as
  `mount_userdata=apfs_extents` with tmpfs as the fallback; a `/data`
  entry with `latemount,check,quota` (ext4) in `fstab.apfs` on
  `/dev/block/mapper/userdata`, or a first-stage entry from generic_init;
  the snowcastle command line; a host script that sets the volume up over
  `ios-ssh.sh`. One to two days, plus phone tests.
- **Performance:** native NVMe speed (dm-linear is a table lookup). It
  frees the RAM that tmpfs `/data` holds now (about 1 GB at the moment).

### 2. A new APFS volume, used directly

As a file system for `/data` through `apfs.ko`, this has every problem of
option 1 (container-wide write path, 16 KiB pages), and Android would also
lack SELinux xattr labels and quota on APFS. As a home for the image of
option 1b, it is the recommended place (above). iOS 16 tolerates extra
volumes. Whether a new volume comes out encrypted on iOS 16 has to be
checked (step 2 of the plan). (Checked on 2026-11-29, session 2: it is
not encrypted.)

### 3. Repartitioning: shrink the container, add GPT partitions

- **Feasibility:** documented for A11 by HoolockLinux (`resize_apfs` with
  Apple's own resize, then `gdisk`). snowcastle's `normal` scheme and
  generic_init's `std_parts` mode then work unchanged (partitions named
  `userdata`, `metadata`). It is the cleanest end state: no dependency on
  iOS leaving a file alone, and no generic_init patch.
- **Risk to iOS booting: moderate to high, and partly unknown.** The
  container shrink is Apple's code (safer than Linux writing APFS), but
  it needs free space without snapshots in the way, and it freezes iOS
  while it runs. The GPT rewrite is manual: one wrong start sector or
  type code and iOS no longer boots. Nobody has documented whether iBoot
  on A11 and iOS 16 are fine with extra partitions after the container,
  and what an OTA update, "Erase All Content and Settings" or a restore
  does to them (a restore repartitions the whole disk). Any mistake means
  a DFU restore, which moves the phone off 16.1.1 for good, and the GPU
  firmware and other recipes are pinned to iOS builds. The jailbreak
  would then also have to be redone (an erased phone qualifies).
- **Data loss risk:** iOS's container if the GPT goes wrong. Shrinking
  needs a full backup first (`adb exec-out dd if=/dev/block/nvme0n1` to
  the Mac: 64 GB, read-only).
- **Effort:** building and signing `resize_apfs` and `gdisk` for iOS with
  their entitlements, the snowcastle `normal` scheme (ext4 `system` and
  `vendor` in partitions, or keep the images in APFS and use only
  userdata partitions, which needs `mount_system=imgs` together with
  `mount_userdata=std_parts`), and testing iOS boot afterwards.
- **Verdict:** worth doing later (`PLAN.md` phase 6 already lists it),
  once 1b has run for a while, if at all. It is not the first step.
  (Not attempted as of 2026-12-07.)

### 4. Other ideas

- **NVMe namespaces:** Apple's NVMe controller (ANS2) has fixed
  firmware-defined namespaces (`nvme0n2`-`n8`: syscfg and other small
  areas, 4 KiB to 16 MiB) and no namespace management. Not usable.
- **Storage on the Mac over USB** (network block device over the USB
  network gadget, or the like): the phone is the USB device, so the
  kernel would need NBD and a server on the Mac, `/data` would disappear
  whenever the cable does (Android crashes), and it is not persistent
  without the Mac. Not practical. The Mac is needed at boot anyway, but
  not while Android runs.
- **A bigger tmpfs:** no RAM to spare (300 MB available with 2.8 GB
  total).
- **Persisting selected directories through the Mac** (`adb pull` of
  settings and app data before reboot, `adb push` after boot): a stopgap
  at best. Apps and settings come back only after a restart of the
  framework, and anything not pulled is lost after a forced reset.
- **Swap to zram:** already there (`fstab.zram`); it does not make
  anything persistent.

## Recommendation

**Option 1b in a new APFS volume:** iOS creates a dedicated unencrypted
APFS volume `Android` with one pre-allocated `userdata.img`. Linux maps
the file's extents read-only from APFS's point of view, through
dm-linear, after checking them at every boot, and mounts ext4 `/data` on
top. Linux never writes APFS. tmpfs stays as the automatic fallback.
`/metadata` stays tmpfs at first (a second small `metadata.img` the same
way later). Repartitioning stays a possible later step, after a full-disk
backup.

(Implemented as recommended on 2026-11-29. The `metadata.img` and
repartitioning are not started.)

## Plan

Every step on the phone is read-only until step 5, and step 5 writes
only inside the test file. iOS-side commands run over
`scripts/host/ios-ssh.sh` with the phone jailbroken (`palera1n -l`).

State on 2026-12-07 (the plan below is as written on 2026-11-28; the
sessions are in the last section):

- Steps 1 to 4: done on 2026-11-29, sessions 0 to 2. Differences: the
  volume is made on `/dev/disk1`; there is no `apfs_deletefs`; the
  dm-linear table points into a loop device over the partition, not at
  `nvme0n1p1` itself.
- Step 5: done, sessions 2 and 3. The repeat with a forced reset in the
  middle of writing is not recorded as done.
- Step 6: done in session 1, before the write test and not with `dd`:
  `xd-ios-file` writes the file, and the ext4 file system in it comes
  from the Mac. The test file was deleted later, after the first use.
- Step 7: done, `android/patches/device/mainline/generic/0002` and
  `USERDATA=apfs_extents`. Nothing is formatted on the phone. `imgs`
  mode's bugs are documented above and not fixed.
- Step 8: `fsck_apfs -n -l` was run once after real use and was clean
  ("The build", 2026-11-29). No later run, no `e2fsck -n` after use and
  no backup of `/data` are recorded.

1. **Read-only survey on iOS** (no changes):
   - `mount; ls -l /dev/disk0s1s*` lists the container's volumes and
     mounts.
   - `df -h /private/preboot; du -sh /private/preboot/*` gives the
     container's free space and preboot's real usage.
   - `/sbin/fsck_apfs -n -l /dev/disk0s1` is a read-only check of the
     live container: the baseline, to compare with later. Check its
     flags against the usage text on the phone first.
   - `ls /sbin/newfs_apfs /System/Library/Filesystems/apfs.fs/` shows
     which APFS tools iOS ships (`newfs_apfs`, `apfs_deletefs`).
   - The same on Android (already done on 2026-11-28, see the table at
     the top): `cat /proc/partitions`, `df -h`, `dmesg | grep -i apfs`
     right after boot, to see which volumes the module calls encrypted.
2. **Create the volume** on iOS (the first change, and an undoable one):
   `newfs_apfs -A -v Android /dev/disk0s1`. Note the new `disk0s1sN`, then
   `mkdir /tmp/a && mount_apfs /dev/disk0s1sN /tmp/a`. Run `fsck_apfs -n -l`
   again; the container should be as clean as before. Undo:
   `apfs_deletefs disk0s1sN`.
3. **Test file with a known pattern, 256 MiB.** On the Mac, make a file
   whose every 4 KiB block starts with a magic number and its own block
   index. Copy it in with `ios-ssh.sh 'cat > /tmp/a/userdata-test.img' <
   pattern.img`, compare `shasum`, `umount /tmp/a`. Boot Android.
4. **Read-only verification on Android** (no writes):
   - `dmesg | grep -i apfs` must show the new volume without "volume is
     encrypted".
   - Mount the new volume read-only by hand
     (`mount -t apfs -o ro,vol=N /dev/block/nvme0n1p1 /mnt/x`), compare
     the file's checksum with the Mac's, and read its extents (a small
     static fiemap tool pushed to `/data/local/tmp`).
   - Build a **read-only** dm-linear device from those extents
     (`dmctl create userdata-test -ro linear <start> <sectors>
     /dev/block/nvme0n1p1 <physical sector> ...`, one target per extent,
     in 512-byte sectors) and check that every
     block carries its own index. This proves the extent mapping without
     writing anything.
5. **Write test, inside the test file only:** recreate the dm device
   read-write, write a second pattern through it, `sync`, `adb reboot`,
   jailbreak into iOS, copy the file back to the Mac
   (`ios-ssh.sh 'cat /path/userdata-test.img' > back.img`) and compare
   with the second pattern. Then `fsck_apfs -n -l /dev/disk0s1` must be
   as clean as the baseline, and iOS must boot normally (Settings,
   storage). Repeat once with a forced reset in the middle of writing.
6. **The real file:** delete the test file, then create
   `userdata.img` (16 GiB) with `dd if=/dev/zero bs=1m count=16384` on
   iOS (fully allocated; confirm from Linux that fiemap shows no holes),
   and add `userdata.uuid`.
7. **generic_init and snowcastle patches:** add the
   `mount_userdata=apfs_extents` mode with the checks above and the tmpfs
   fallback, plus the `/data` fstab entry with `quota` and no
   `formattable`. Format once by hand from adb
   (`mke2fs -t ext4 -U <uuid> -O quota -E quotatype=usrquota:grpquota:prjquota`
   on the dm device) after the superblock check has been exercised on
   the test file. While doing this, also fix `imgs` mode's APFS
   `rw`/filesystem-list bugs, or document them.
8. **After the first boots with persistent data:** `fsck_apfs -n -l` on
   iOS after each of the first few Android sessions; `e2fsck -n` on the
   mapped device from Android; a backup of `/data` to the Mac before
   larger changes.

What can still go wrong, and what catches it:

| Risk | Caught by |
| --- | --- |
| Our fiemap or table code maps wrong blocks | Steps 4 and 5 (pattern checks in both directions) before real data; at boot, the superblock UUID check and the optional extent-list comparison |
| iOS or the jailbreak deletes or rewrites the file (preboot lost its `android` folder twice) | Per-boot checks, then tmpfs fallback; the dedicated volume makes it unlikely |
| A new iOS volume comes out encrypted | Step 4: then use preboot as the volume, with the same checks (did not happen, session 2) |
| Forced resets lose recent writes | ext4 journal; `adb reboot` before DFU, as now |
| Someone mounts the APFS volume read-write from Linux | Never pass `readwrite`; generic_init and the scripts mount APFS only with `ro` |

## Implementation and test sessions

Written on 2026-11-29, before the first run on the phone. (All of it
ran the same day: sessions 0 to 5 and "The build" below.) One change from
the plan above: the ext4 file system is made on the Mac, not formatted on
the phone. iOS writes it into the file (step 6), so Android never formats
anything, and nothing on Android writes outside the test file before
iOS has checked the write test.

| Piece | What it does |
| --- | --- |
| `tools/userdata/xd-userdata.c` (`build.sh`: static aarch64 for Android, and for the Mac) | `gen`/`check` the test pattern (every 4 KiB block: magic, index, seed, a splitmix64 stream); `fiemap` (the image's extents, with the checks of option 1b; `--table` gives dmctl targets); `write` (only to the dm device named `xd-utest`, of the exact size, after verifying that every block already holds an expected pattern; `--forever` for the forced-reset test); `sb` (ext4 magic and UUID) |
| `tools/userdata/xd-ios-file.c` (arm64 iOS, ad-hoc signed) | `extents` (iOS's own view, `F_LOG2PHYS_EXT`), `create` (a fully written file of zeros), `patch` (writes a record stream inside the file, never past its end), `sha256` |
| `scripts/host/userdata-image.py` | `make`: `.cache/userdata/userdata.img` (16 GiB, sparse on the Mac) with Android's own `mke2fs` and `mke2fs.conf` from platform-tools, `-I 512 -O quota,project,metadata_csum,64bit`, a random UUID into `userdata.uuid`, `e2fsck -n` afterwards; `stream`: its non-zero blocks (about 130 KB at 1 GiB) for `xd-ios-file patch`; `sha256` of the whole image. Tested on the Mac: zero file + stream gives the same hash as the image |
| `scripts/host/userdata-ios.sh` | `survey`, `fsck [FLAGS]` (`fsck_apfs -n`), `create-volume --yes` (refuses without `apfs_deletefs` to undo it, unless `XD_NO_UNDO=1`), `stage1`, `verify`, `delete-volume --yes`. Finds the volume by the device name recorded at creation and confirms the marker file `android-data/XD-VOLUME` (mounted read-only first) before writing |
| `scripts/host/userdata-android.sh` | `selftest` (FIEMAP and a read-only dm-linear device on the existing `vendor.img` in preboot, compared with the file by SHA-256), `readonly` (stage 4), `write` (stage 5), `reset-test`, `cleanup`. Takes the phone lock unless `XD_LOCK_HELD=1` |
| `android/patches/device/mainline/generic/0002` | `androidboot.mount_userdata=apfs_extents` in `generic_init` (`userdata_extents.cpp`): the volume scan, the checks, dm-linear device `xd-userdata` into a loop device over the APFS partition (node `/dev/block/xd-userdata` made by generic_init itself, since first-stage ueventd may be finished), the ext4 UUID check, a read-only `noload` trial mount, then `/data` as ext4 with `check,quota` in the first stage; `/cache` and `/metadata` stay tmpfs. Any failure: tmpfs, and the reason in `/dev/xd-userdata-status`. Checked: applies after 0001 to `lineage-23.2`; `userdata_extents.cpp` compiles against stub headers; not built in AOSP yet (built since: sessions 2 and 4 ran a build with it, and "The build" has the fixed version) |
| `scripts/build/build-lineage.sh` `USERDATA=tmpfs\|apfs_extents`, `scripts/host/payload-test.sh --set-bootarg KEY=VALUE` | The mode is only a command-line switch, and Android takes the first occurrence of a key, so the payload's value is replaced, not appended. A build's payload can be switched on the Mac |

**Session 0 (2026-11-29, on the phone, read-only):** a dm-linear table
cannot point at `nvme0n1p1` itself. The kernel refuses to load it with
EBUSY (`DM_TABLE_LOAD failed ... Device or resource busy`), because dm
claims its devices exclusively and the mounted APFS (preboot, which
stays mounted for the loop-mounted Android images) already holds the
partition's claim. Claiming the whole disk fails for the same reason.
So the tables point into a **loop device over the whole partition**
instead: the same offsets, the same size (63,999,954,944 bytes, checked),
used only through the dm device (`CONFIG_BLK_DEV_WRITE_MOUNTED=y` allows
the read-write loop for the write stage). With that, `selftest` passed:
`vendor.img` in preboot (31 extents) has the same SHA-256 read through the
read-only loop and dm-linear device as read through Linux's apfs. The
FIEMAP extents, the table and the dm path are right on this phone. The
scripts and patch 0002 use the loop (direct I/O in generic_init).

**Session 1 (2026-11-29, jailbroken iOS 16.1.1):**

- iOS 16 synthesizes the APFS container as its own disk: volumes are
  `/dev/disk1s1`-`s7` (System, Data, xART, Baseband Data, Hardware,
  Preboot, Update), and `/dev/disk0s1` is only the physical store
  (`fsck_apfs` checks that; `newfs_apfs -A` takes `/dev/disk1`). Linux's
  `vol=5` is iOS's `disk1s6`. Only the sealed system volume has a
  snapshot (the OS update one); preboot and data have none.
- Tools: `newfs_apfs`, `mount_apfs`, `fsck_apfs` in `/sbin`; `df`, `du`,
  `dd`, `sha256sum`, `snaputil` from palera1n's bootstrap in `/var/jb`.
  **No `apfs_deletefs`.** `fsck_apfs` has `-l` (live, verify-only lock),
  so the check is `fsck_apfs -n -l /dev/disk0s1`. Baseline: all seven
  volumes and the container OK, no warnings.
- palera1n kills a tool signed ad hoc without entitlements. The undo is
  APFS.framework's `APFSVolumeDelete` through `xd-ios-file delete-volume`:
  with only platform-application and no-sandbox it returned 0xC2E2 and
  deleted nothing; with what `newfs_apfs` itself carries
  (`com.apple.private.security.disk-device-access` and the
  `AppleAPFSUserClient` IOKit user client) it works. The kernel's APFS
  entitlement list has no delete-specific one. Tested on a throwaway
  volume: created as `disk1s8`, not mounted by iOS, deleted, `s1`-`s7`
  left, free space back within iOS's own fluctuation, `fsck_apfs -n -l`
  as clean as the baseline.
- Then the real volume, `Android`, also came up as `disk1s8` (unmounted
  by iOS). `stage1`: the 256 MiB test file (pattern A, 36 extents) and
  the 16 GiB `userdata.img` (54 extents, fully allocated; the ext4
  metadata stream was 16 records, 248 KiB) both hash the same on iOS as
  on the Mac. Container free space went from 42.6 to 26.4 GiB.
  `fsck_apfs -n -l` afterwards: all eight volumes and the container OK,
  no warnings.

**Session 2 (2026-11-29, Android, a build that already had 0002 and
booted with `mount_userdata=apfs_extents`):**

- generic_init fell back to tmpfs ("no APFS volume with /userdata.img"):
  the directory name was empty. `fs_mgr_get_boot_config()` clears its
  output when the key is absent, which wiped the default `android-data`.
  Fixed in 0002 (only a given, non-empty `androidboot.userdata_apfs_dir`
  replaces the default). Until a build with the fix, that build can be
  pointed at the volume with
  `payload-test.sh --set-bootarg androidboot.userdata_apfs_dir=android-data`.
  The fallback itself worked as intended.
- `readonly` passed: the volume is `vol=7` for Linux, with no "encrypted"
  warning (only vol 1, iOS's Data volume, gets one); the test file read
  through Linux's apfs has the Mac's hash; FIEMAP checks OK; Linux's
  extents are identical to iOS's `F_LOG2PHYS_EXT` ones (36 and 54, same
  physical offsets, so iOS reports them relative to the partition as
  well); pattern A in all 65536 blocks through the read-only loop and
  dm-linear device; `userdata.img` through a read-only mapping: ext4
  magic, the Mac's UUID, `e2fsck -n -f` clean.
- `write` passed: pre-check of all blocks, pattern 2 written and synced,
  then 65536 of 65536 blocks pattern 2 both through dm and through the
  apfs file with the page cache dropped.
- `cleanup` left the read-only APFS mount behind: its `pkill -f` matched
  the shell running the cleanup itself. Unmounted by hand; fixed.

**Session 3 (2026-11-29, jailbroken iOS):** `verify` passed. Copied back
through Apple's APFS driver, the test file holds pattern 2 in all 65536
blocks and nothing else. Both files' extents are unchanged and
`userdata.img`'s hash is unchanged (Android only read it). `fsck_apfs -n -l`:
all eight volumes and the container OK, exit status 0, no warnings. iOS
came up normally: all its volumes mounted as before (the Android volume
not), SpringBoard running, no panic reports; the only new report is
iOS's disk-writes resource notice for `xd-ios-file` writing the 16 GiB
image in session 1. Stages 1-5 of the plan are done; Linux writing the
image's blocks through dm-linear leaves APFS consistent.

**Session 4 (2026-11-29, Android, persistent `/data`):** the build's own
payload (which already carries patch 0002, with the empty-directory bug)
booted with `payload-test.sh --set-bootarg
androidboot.mount_userdata=apfs_extents --set-bootarg
androidboot.userdata_apfs_dir=android-data`. generic_init found the image
in APFS volume 7, checked its 54 extents (17179869184 bytes), mapped it as
`xd-userdata`, passed the read-only trial mount, and `/data` came up as
ext4 on `/dev/block/xd-userdata`, read-write, 15 GB (`/metadata` tmpfs).
Status: `ext4 /dev/block/xd-userdata`. Left marker files in `/sdcard` and
`/data/local/tmp`, set `screen_off_timeout` to 314159, joined Wi-Fi, then
`adb reboot` (into stock iOS).

**Session 5 (2026-11-29, Android after a reboot):** the same payload
mapped and mounted the image again; both marker files with their contents,
the setting (314159) and the saved Wi-Fi network survived: Wi-Fi joined by
itself 2 s after the screen came on. Persistent userdata works.

**The build (2026-11-29, `USERDATA=apfs_extents`, fixed 0002):** in the
jailbroken iOS session that copied its images, `fsck_apfs -n -l` was
clean for all eight volumes and the container after Android's writes to
`/data` through the image, and `userdata-test.img` was removed (iOS
mounted the volume, the marker was confirmed first, only that file was
deleted; 27 GB free). The build's own payload, with no override, mounted
`/data` from the image; the session-4 marker, the setting and the saved
Wi-Fi network were all there.

Files in the volume: `android-data/XD-VOLUME`, `userdata-test.img`
(256 MiB, removed once the tests pass; it was removed on 2026-11-29, see
"The build"), `userdata.img`, `userdata.uuid`.
The image's UUID, hashes and the extent lists stay in `.cache/userdata`
on the Mac. Logs (`logs/userdata-*.log`) are git-ignored.

### Sessions

All six sessions are done (2026-11-29); the table is the script of each,
as it was planned. The optional reset test in session 2 was not run.

Reaching iOS from Android: `adb reboot`, then `palera1n -l` and the DFU
button combo. Reaching Android from anywhere: the DFU combo and
`boot.sh`. Stages 1-5 of the plan take three DFU boots (sessions 1-3);
persistent `/data` itself takes two more (4 and 5).

| Session | Where | Steps |
| --- | --- | --- |
| 0 | Android, the current build | `scripts/host/userdata-android.sh selftest` (read-only). **Done 2026-11-29: passed** (with the loop device, see above) |
| 1 | jailbroken iOS (**done 2026-11-29**, see above) | `userdata-ios.sh survey` (check `newfs_apfs`, `mount_apfs`, `fsck_apfs`, `apfs_deletefs`, `df` exist and read the `fsck_apfs` usage); `userdata-ios.sh fsck` (baseline; add `-l` or another flag if the usage says a live container needs it); `userdata-ios.sh create-volume --yes`; `userdata-ios.sh stage1` (test file with pattern A, then `userdata.img` and `userdata.uuid`, each compared by hash with the Mac, iOS's extents saved); `userdata-ios.sh fsck` (should match the baseline). Then the DFU combo to Android |
| 2 | Android, the current build (**done 2026-11-29**, see above) | `userdata-android.sh readonly`: test file hash through Linux's apfs, FIEMAP checks, Linux's extents identical to iOS's for both files, pattern A through a read-only dm-linear device, `userdata.img`'s UUID and `e2fsck -n` through a read-only mapping. Then `userdata-android.sh write`: pattern 2 through dm-linear (after the full pre-check), read back through dm and through the apfs file with the page cache dropped. Optional, instead of `adb reboot`: `userdata-android.sh reset-test`, then the DFU combo while it writes (a forced reset in the middle of writing, as every DFU entry from Android is) |
| 3 | jailbroken iOS (**done 2026-11-29**, see above) | `userdata-ios.sh verify`: the test file copied back and checked on the Mac (every block pattern 2, or 2 or 3 after the reset test; nothing else), both files' extents unchanged, `userdata.img`'s hash unchanged; `userdata-ios.sh fsck` (as the baseline); iOS itself normal (home screen, Settings > General > iPhone Storage). If a build with 0002 is ready, copy its images here as usual |
| 4 | Android, a build with 0002 (**done 2026-11-29**, see above) | payload with `USERDATA=apfs_extents`, or `payload-test.sh --set-bootarg androidboot.mount_userdata=apfs_extents` and `MODE=android-test`. Check `cat /dev/xd-userdata-status` (`ext4 /dev/block/xd-userdata`), `mount \| grep ' /data '`, `df -h /data` (about 16 GB). Put a marker file on `/sdcard`, change a setting, then `adb reboot` |
| 5 | Android again (the reboot lands in stock iOS; DFU from there) (**done 2026-11-29**, see above; the later `fsck` too, see "The build") | The marker and the setting are still there; `dmesg \| grep -i -E 'userdata\|ext4'` shows a clean mount. A later jailbroken iOS session: `userdata-ios.sh fsck` once more |

Session 3 is the one independent check (Apple's own APFS driver reads the
blocks Linux wrote, and `fsck_apfs` checks the container). Skipping it
would save one DFU boot; it should not be skipped.

If anything fails: `userdata-android.sh cleanup` removes the dm devices
and the read-only mount; `userdata-ios.sh delete-volume --yes` removes the
volume. The current build keeps `/data` on tmpfs regardless, and a
0002 build without the `apfs_extents` switch behaves exactly like today.
(Written before session 4. Now every build has 0002; without
`USERDATA=apfs_extents` it keeps `/data` on tmpfs, and with it tmpfs is
only the fallback when a check fails.)
