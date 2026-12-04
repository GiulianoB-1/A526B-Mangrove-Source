<p align="center">
  <img src="assets/mangrove-kernel-banner-v2.png" alt="Mangrove Kernel: mangrove forest illustration" width="760">
</p>

# Mangrove Kernel

**An Android 16 kernel project for the Samsung Galaxy A52 5G (SM-A526B / a52xq), migrating the device from TouchGrass Linux 4.19 to Linux 5.10 GKI.**

Mangrove Kernel brings Qualcomm and Samsung downstream hardware support to the Android 12 GKI 5.10 kernel foundation, targeting the UN1CA Android 16 ROM. The project aims to preserve the device's original hardware functionality while providing a newer, maintainable kernel base, improved compatibility with modern Android, and opportunities for performance improvements.

Development has moved from the historical phase-based build pipeline to a complete, directly maintained kernel source tree. The current main source tree is based on **Linux 5.10.252**.

> **Experimental project.** Android boots and many major hardware features now work, but the port is still under development. Hardware-tested milestones do not imply daily-driver readiness or authorization to flash an unreviewed build.

## Current development status (4 December 2026)

The following table distinguishes demonstrated functionality from incomplete or unvalidated features. The latest documented hardware-verified source milestone on main is P491 PERF1 (29 November 2026).

| Subsystem | Status |
| --- | --- |
| Boot / Android userspace | Working on UN1CA Android 16; full bootloader command line restored, with in-kernel SCM, IPA and ADSP autostart |
| Display / GPU | Working; previously reported display flicker fixed |
| Touch | Basic touchscreen operation demonstrated; boot-time touch regression not recently revalidated |
| Modem / mobile data | Modem and LTE data working through IPA; modem restart/recovery and voice-call audio require further validation |
| Audio / loudspeaker | Working: protected TAS loudspeaker playback, ringtones, notifications and deep-buffer music; Samsung SoundBooster controls restored |
| Audio / headphones | Working: 3.5 mm jack detection, music playback, volume control and switching back to loudspeaker after unplugging |
| Audio / microphone | Main microphone recording works through the Android audio HAL; headset microphone, earpiece and voice-call audio not yet verified |
| Bluetooth | Software A2DP playback works with hardware offload disabled; native Bluetooth audio offload remains under development |
| microSD | **Working read/write:** SDXC/exFAT at 50 MHz High Speed; data integrity, reboot, unmount/remount and suspend/resume tested. SDR104/UHS-I 1.8 V mode and mounted hot-plug remain unvalidated |
| Internal / emulated storage | Android boots from internal storage; legacy storage compatibility and Voice Recorder file-save errors remain under investigation |
| Memory / performance | Native ZRAM operational (8 GiB configured by ROM); Android Common Kernel VMA padding fixes hardware-tested. Further scheduler and storage performance work remains |
| Battery / charging | Battery measurements and charging bring-up progressed; complete charging policy, cable-change handling and thermal safety have not been comprehensively revalidated |
| USB data | USB/ADB brought up previously; reliable ADB/MTP and USB suspend/resume need further validation |
| RTC / power keys | Functional in earlier hardware testing |
| Wi-Fi, camera, video, sensors | Remaining porting or validation work; no current comprehensive hardware verification claimed |

## Hardware-verified milestones

| Milestone | Result |
| --- | --- |
| [P485](https://github.com/GiulianoB-1/A526B-Mangrove-Source/tree/verified/p485-headphone-jack-and-ipa) | Headphone jack detection and playback, IPA/LTE coexistence |
| [P486](https://github.com/GiulianoB-1/A526B-Mangrove-Source/tree/verified/p486-mic) | Main microphone and automatic sound card registration |
| [P488](https://github.com/GiulianoB-1/A526B-Mangrove-Source/tree/verified/p488-cmdline-autostart) | Full bootloader command line and in-kernel subsystem autostart |
| [SD2](https://github.com/GiulianoB-1/A526B-Mangrove-Source/tree/verified/sd2-sdcard-rw-hs) | microSD High Speed read/write, data integrity and suspend/resume |
| [SPK4](https://github.com/GiulianoB-1/A526B-Mangrove-Source/tree/verified/p487-loudspeaker) | Protected loudspeaker playback and native PCM routing |
| [SPK5](https://github.com/GiulianoB-1/A526B-Mangrove-Source/tree/verified/p487-soundbooster) | SoundBooster and deep-buffer loudspeaker music playback |
| [PERF1 / P491](https://github.com/GiulianoB-1/A526B-Mangrove-Source/tree/verified/perf1-zram) | Native ZRAM and ACK VMA padding fixes |

See the [hardware verification log](https://github.com/GiulianoB-1/A526B-Mangrove-Source/blob/main/ci/VERIFIED.md) for exact tested source revisions, build artifacts, checksums, observed results and limitations. A newly rebuilt image is not automatically equivalent to the hardware-tested boot package.

## Active development priorities

- **Bluetooth:** P490 BTA1 native Bluetooth audio path; build/package validation is not hardware confirmation.
- **Storage:** P489 STOR1 legacy storage compatibility investigation, including sdcardfs; experimental work is not promoted as a working filesystem.
- **Performance:** PERF2 scheduler responsiveness, further memory management and storage performance improvements; controlled comparisons against TouchGrass.
- **Audio and modem:** earpiece, headset microphone, voice-call audio, modem restart recovery and remaining routing validation.
- **Remaining hardware:** charging and thermal safety, USB reliability, Wi-Fi, camera, sensors and higher-speed microSD modes.

## Source and build

| Repository / resource | Purpose |
| --- | --- |
| [A526B-Mangrove-Source](https://github.com/GiulianoB-1/A526B-Mangrove-Source) | Complete kernel source tree and active development |
| [A526B-Mangrove-Kernel](https://github.com/GiulianoB-1/A526B-Mangrove-Kernel) | Historical build pipeline, project archives, reference artifacts and migration history |
| [Direct-source build workflow](https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/workflows/direct-source-build.yml) | Kernel compilation and build validation |
| [Source safety audit](https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/workflows/source-safety-audit.yml) | Source and provenance checks |
| [P479 baseline provenance](https://github.com/GiulianoB-1/A526B-Mangrove-Source/blob/main/ci/BASELINE-PROVENANCE.md) | Reconstructed direct-source baseline, reference hashes and equivalence evidence |
| [P479 reference release](https://github.com/GiulianoB-1/A526B-Mangrove-Kernel/releases/tag/p479-equivalence-reference) | Original historical reference build |

- **Upstream foundation:** Android common `android12-5.10-2026-04_r1`, originally pinned at `f960ed27302b1ff8e61e152fc202554d778deccd`.
- **Downstream hardware reference:** TouchGrass Linux 4.19 and device-specific Qualcomm/Samsung drivers.
- **Source strategy:** ordinary direct Git source commits instead of reconstructing the entire kernel through historical patch chains. The immutable `p479-baseline` tag preserves the migration baseline.
- **Verification:** compile and source audits, boot package checks, hardware testing and exact verified tags. The P479 equivalence proof does not establish byte-for-byte identity of the rebuilt kernel Image.

## Kernel identity

The project name is **Mangrove Kernel**. Branded builds use the `-Mangrove` kernel release suffix. The running kernel version can be checked with:

```sh
uname -r
cat /proc/version
```

Historical phase numbers, GKI artifact names and TouchGrass references remain for reproducibility and provenance.

## Safety and testing

Keep a known-good rollback boot image and use a known-good kernel for normal or unattended charging until the complete Mangrove charging and thermal policy is validated. Experimental builds require separate review and explicit flash authorization. Preserve user data and avoid unreviewed partition changes.

A successful CI build alone does not establish hardware compatibility. Only phone-tested, reviewed milestones are promoted to main and recorded in the verification log.

## Development principles

- Preserve known-good hardware behavior and source provenance.
- Prefer real downstream hardware drivers and interfaces over placeholders or simulated success.
- Isolate subsystem changes and validate regressions before promotion.
- Maintain a reproducible, auditable source tree and exact hardware-tested references.

Mangrove Kernel is an independent device port, distinct from upstream Linux, Google GKI and the TouchGrass reference implementation.
