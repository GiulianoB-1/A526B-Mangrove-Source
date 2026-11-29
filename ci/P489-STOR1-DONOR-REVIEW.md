# P489 STOR1 donor pin and pre-port review (NO FLASH)
Base 77c8f25016d13c4244f4cce16e16a7491089f7de. ACK android11-5.4 last path-touch commit c6d419d9ff6ee687a83dc4798e0e0be46fa3050a removes sdcardfs; its direct parent 2f41feec854395eef8cb61f1d1501baa8692607d is the pinned donor. Verified via GitHub aosp-mirror/kernel_common commits?sha=android11-5.4&path=fs/sdcardfs and contents at parent. The earlier android-5.4 removal e56ab22f5dae belongs to a divergent history, not the branch pin; its parent has identical 13 sdcardfs blobs. TG donor 92f8a33cd07a53e0ad1680003ed0718d955a7c3b.
## All 13 file comparison (line counts include possible trailing blank)
| File | ACK | TG | Comparison |
|---|---:|---:|---|
| Kconfig |14|14| identical |
| Makefile |8|8| identical |
| dentry.c |197|217| different |
| derived_perm.c |478|488| different |
| file.c |468|468| identical |
| inode.c |825|832| different |
| lookup.c |469|465| different |
| main.c |463|519| different |
| mmap.c |88|88| different |
| multiuser.h |54|54| identical |
| packagelist.c |883|883| identical |
| sdcardfs.h |666|688| different |
| super.c |315|359| different |
ACK has fs_context parsing including fsuid/fsgid/gid/mask/derive_gid/default_normal/unshared_obb/debug, so these do not require blindly copying TG old mount parser. TG has differing remount and root-credential behavior; review exact semantics, not wholesale transplant. Keep ACK configfs package list. No privilege relaxation. CONFIG_CONFIGFS_FS=y already.
## Separate VFS review before driver enable
permission2: per-mount uid/gid/mask permission evaluation, preserve DAC/LSM and lookup/write callers; setattr2: per-mount attribute policy and lower VFS checks; d_canonical_path: preserve stacked path lookup/security callers; vfs_path_lookup: inspect availability and export only as required; mount-private data: allocate, copy on clone, free on unmount, preserve remount and fs_context lifecycle. Review all call sites, locking and error cleanup before enabling. No F2FS/encryption changes or user-data migration.
## FUSE passthrough blocker
Current main fs/fuse/passthrough.c:197-243 fget(lower_fd), checks f_op read_iter/write_iter (not f_mode), stores same file pointer; 246-271 consumes handle and assigns to ff->passthrough; fs/fuse/file.c:140-156 calls setup after FUSE_OPEN but ignores return. This is one-shot handle per upper file, not proof of distinct lower open with matching access flags. If userspace supplies a reused read-only lower FD, backing retains its mode; cannot rely on write_iter existence. Stack-depth check also needs testing with sdcardfs. Must audit read/write/mmap paths and validate per-open backing file and credentials/access flags without escalating lower FD rights or silently accepting invalid handle; safe fallback to normal FUSE if unsupported, reviewed separately. No automatic chown/chmod, no fstab, no DT, no ICE.
Status: donor pinned, source/VFS port not implemented; no build/flash.
