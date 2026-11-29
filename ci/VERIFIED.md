# Hardware-verified source milestones

## Standing promotion policy

- Promote only phone-tested functionality reported by Giordano and reviewed by Claude. A successful build alone is not hardware confirmation.
- Fast-forward main to the verified source, or use a normal merge commit if history diverged; never rewrite or force-push main.
- Tag the exact hardware-tested source commit `verified/<phase>-<feature>`, record the boot SHA256 and limitations here, and require green CI on main.
- Start subsequent work branches from updated main; keep unconfirmed experiments on feature branches.
- Do not change kernel code, remove diagnostics, or reformat during promotion. Diagnostic cleanup is separately reviewed. NO FLASH remains in force until review.

## P485: headphone jack and IPA

- Recorded: 2026-11-25 (hardware confirmation reported by Giordano and Claude in the promotion instruction).
- Tested source: `8f2008903bec32cfd5b0ce0cb42cf2415f51c9bf`
- Verification tag: `verified/p485-headphone-jack-and-ipa` (points to tested source, not this documentation commit).
- Original successful CI: https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/45414153140
- Boot image: `MANGROVE-P485-A3C-HLT.boot.img`
- Boot image SHA256: `6b1ea921d07c440e74277f07a6d243e5bde5b2bb3fc6dff4385b3a5d160a82e0` (CI log and SHA256SUMS check).
- Artifact: https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/45414153140/artifacts/14931813996

### Confirmed on hardware

- Sound card registers.
- Headphone jack detection: MBHC to Android h2w.
- HAL music playback on the 3.5 mm jack, normal volume and volume keys (IMPED_SENSING HPH Digital Volume).
- ADSP+IPA mode alongside audio: modem running, Cellcom LTE, rmnet_ipa0 packets.

### Not working or not confirmed

- Microphone silent; P486 candidate fix is awaiting hardware validation.
- Speaker/TAS not ported.
- Card auto-start can miss a slow ADSP; P486 candidate fix is awaiting hardware validation.
- Voice Recorder storage EACCES.

Main rebuild is required after promotion; it is a separate build, not the hardware-tested boot image. The P485 limitations above are historical; see P486 below.

## P486: main microphone and APR card auto-start

- Recorded: 2026-11-25; phone results reported by Giordano and reviewed by Claude.
- Tested source: `585e7d062db0715e42a1b5bd366aed43031d29f2`
- Verification tag: `verified/p486-mic` (exact tested commit).
- Successful original CI: https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/45625443705
- Boot image: `MANGROVE-P486-A3C-HLT.boot.img`
- SHA256: `91dfc326c52bb71c3fece2a07bb3901bf2b980c1dbfb82b276ad265706526087` (original CI log, SHA256SUMS passed).
- Artifact: https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/45625443705/artifacts/15029670811

### Confirmed on hardware

- Main microphone records real audio through Samsung Voice Recorder/HAL and playback is audible.
- WCD938x TX path: MIC BIAS → ADC1 → SoundWire TX → TX_CDC_DMA_TX_3 → ADSP. Reported TX trace start: micbias, enable_adc, connect_port (step 11), enable_req, clk_rate, datapath enable (step 19); clean shutdown steps 21–29.
- Sound card auto-starts at boot via the APR LOADED event (approximately 15 s), without any app or manual knob: CARD_AUTO at 13.831206 s, source=apr_loaded at 13.831222 s, CARD_ENABLE rc=0 at 13.833282 s, SND_CARD_REGISTER rc=0 at 15.116817 s; /proc/asound/cards reports litolagoonmtpsn.
- P485 headphone jack detection, headphone playback and HPH volume, ADSP+IPA modem/LTE coexistence retained, per hardware review.

### Not working or not confirmed

- Loudspeaker (TAS256x on QUIN MI2S) and earpiece not ported.
- Voice-call audio not confirmed.
- Headset-mic (ear-mic) not tested.
- Voice Recorder file-save EACCES (storage/MediaProvider suspected, separate from audio).

Main CI must pass; its rebuilt image is not the original tested artifact. P487 remains experimental until hardware-confirmed and reviewed. NO FLASH.

## P488: full bootloader command line and in-kernel autostart

- Hardware-tested source: `152b999e379b023cd8a47857b895ee313297ca60`
- Verification tag: `verified/p488-cmdline-autostart` (exact tested source).
- Original successful CI: https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/45693194194
- Boot SHA256: `6b8f93cd166b7e9b4170dda1397d853cfc2a49dd79d04c684fda9a551adc2e82` (package CI).
- Artifact: https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/45693194194/artifacts/15061755515
- Confirmed: COMMAND_LINE_SIZE=4096, /proc/cmdline 2947 bytes, all 33 previously truncated args restored, Samsung ro.boot.* parity; SCM -> IPA -> ADSP in-kernel autostart, APR card auto-start, 27/0 routes, C2 log gating, LTE.
- Pending: loudspeaker/earpiece (P487-PROBE passed separately, SPK1 pending), microSD RW (SD1 RO passed separately, SD2 pending), B2 modem SSR -> IPA notifier miss, B2DIAG 511-byte test, call audio and BT audio. No experimental TAS or SD branch promoted.
- Known cosmetic limitation: /data f2fs lacks format-time project_quota; no reformat, no kernel workaround or fake ioctl success.
- Main rebuild distinct from tested image. NO FLASH until Claude reviews.

## SD2: microSD read-write High Speed (hardware confirmed)
- Tested source: `4391a128b1afcd191afb49ad86efe7eb8a3b2903`; tag `verified/sd2-sdcard-rw-hs` targets this exact commit.
- Successful build: https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/46255388312; artifact 15307504423; SD2.boot.img SHA256 `289fa179536e799f60b80bb1200706146b0f8cb0e033b04c8000720aa97a3804`.
- Confirmed: SDHC1 refused; SDHC2 50MHz actual, 4-bit, 3.0V signalling, VDD 2960000 and VQMMC 2950000 uV; 119GiB SDXC exFAT mounted RW; 256MiB random write/read SHA256 identical after cache drop, reboot and Settings unmount/remount; write ~12MB/s, read ~21MB/s. Seven successful system suspends, six logged rail-off/resume present cycles; cleanup sync succeeded; all four error counters zero, no MMC/exFAT/I/O errors.
- Limits: High Speed only, not TG SDR104/1.8V (SD3 later); mounted hot-plug untested; 7c4000 permanently refused on lagoon. SPK1 safe fail remains separate. No DT/fstab changes. NO FLASH until review.

## P487-SPK4: protected loudspeaker primary playback
- Tested source: `36e661a38718e0bb1d831ddf6c1dbcaedfb5cd7d`; tag `verified/p487-loudspeaker` targets this exact commit.
- Successful independent PCMNUM, PRIMARY, APP-CFG builds and package: https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/46284986436; artifact 15321443236; P487-SPK4.boot.img SHA256 `390a750b06a620928e3ccbc6fe1ec86693ed5c401108cd4171c17505017da429` (package CI verified); kernel build Sun Nov 29 17:02:19 UTC 2026.
- Hardware: audible ringtone/system sounds, two protected sequences at 27s and 291s: Media2 IV capture QUIN TX idx4 3.072MHz, 0x1017 START ACK, Media11 primary PCM24 QUIN RX 0x1016 start, IV held at unmute, seven calibration ACKs, TAS STREAM ch=3 calib_valid=1 RE 3156213/3282042 (6.02/6.26 ohm) TCAL 30/30, power then clean PRE_PMD and IV STOP ACK. Emax 0.04/0.05, Tmax 37/34 C, EO/TO zero, IRQ count zero, no critical error.
- PCM numbering, Media11 and app-type controls confirmed: capture app 69944 ACDB4, headset playback app 69941 ACDB10, ADM no longer 0/0; WCD TX 0xb037 and RX 0xb030, LTE, lpass/mss, SD2 and cmdline 2947 retained. Deep-buffer speaker music remains silent despite protected chain; SoundBooster hypothesis separately investigated. Headset music audible.
- Limits: earpiece/receiver switching and call audio unverified; Samsung adaptation not ported (slot40 ignored), COPP token and per-session EC-ref fail closed, appcfg registration currently fatal (next phase), pre-existing bolero read -22 noise. Voice Recorder file save EACCES is separate storage issue. Bluetooth offload missing, software A2DP works with offload disabled. No calibration/DT/user-data changes. Main rebuild is separate from hardware-tested image. NO FLASH until review.

## P487-SPK5: SoundBooster deep-buffer loudspeaker playback
- Hardware-tested source: `886394793d68b20b6819db361b27fbc7df280585`; intended immutable tag `verified/p487-soundbooster`.
- Successful build: https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/46297936889; artifact 15325138413; artifact ZIP SHA256 `14ce29c0cd8855ec3ead75679c7145d3959a10e5145bcaf9a0b2899a0e3f0bef` (not boot image SHA). Build 18:56:12 UTC, 2026-11-29.
- Hardware confirmed Poweramp and YouTube loudspeaker music via deep-buffer Media1; all five SB controls present, HAL SB RX Volume follows index (14–455); deferred gain applied after FE0 ADM map, COPP0 rc=0; rotation and flatmotion rc=0. User confirmed ringtone, notifications, headphone playback and loudspeaker playback after headphone disconnect.
- Limits: earpiece and FM SB untested; routing_lock held across bounded ADM SB send; CMD_EOS failed cmd_pending 0x8 at close (reported cosmetic). Main rebuild is not the hardware-tested image. NO FLASH until review.

## P491 PERF1: native ZRAM and ACK VMA padding fixes (hardware verified)
- Tested kernel source `8df0d65c6cc2f6b0a3ef6f7996c9e527aec398f6`; package commit `5d71e196afcb9b22491114c9520528a9daa99609`; tag `verified/perf1-zram` targets exact tested package/source tree.
- Compile run https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/46303680090 artifact 15328230602; package run https://github.com/GiulianoB-1/A526B-Mangrove-Source/actions/runs/46308373870 artifact 15328143547 ZIP SHA256 `723b5dc8f7f8baa95c657bd7213ea5072f824b8ef018089ed27efa21e4911a8a`. Kernel built Sun Nov 29 19:57:28 UTC 2026. Claude accepted package preservation and digest checks.
- Hardware at uptime 184s: ROM configured zram0 8388604 KiB, loop50 backing, 1.1 GiB used, lzo-rle, max_comp_streams 8, 1.16 GB original / 386 MB compressed; bd_stat 0 and writeback_limit_enable 0; no failed zram attribute writes reported. No pgsize_migration WARNs observed; ACK aab7e0181a20b53582b3d905f3564a6ded3bfabc and 1d74a9ffed960c12fce2ce23d58526a1d4b8c02d. IO PSI full avg10 0.00 vs previous 25% (different runtime samples, not controlled benchmark). User reports improved but slower than TG.
- Limits: actual writeback untested; P1b dedup/recompress/LRU writeback not ported; literal ROM fstab/init RC audit open; remaining scheduler responsiveness PERF2 separate. ICE frozen. No new flash authorization; main rebuild distinct from tested image.
