# Local firmware (not in git)

Files placed here are packed into the boot ramdisk under `/lib/firmware`,
keeping the same sub-path. Example: `firmware/apple/pmp-t8015.bin` becomes
`/lib/firmware/apple/pmp-t8015.bin`, which is the name the kernel asks for.

Everything in this folder except this README is ignored by git: these files
are Apple's and come from our own device's firmware, so they stay local.

To boot without them again, move the files out of this folder and re-run the
payload step of `scripts/build/build-bootchain.sh`.

`apple/pmp-t8015.bin` may be a patched copy for the GPU experiments:
`scripts/host/pmp-patch.py --show` says which, `--restore` puts Apple's
original back (see `docs/GPU.md`).
