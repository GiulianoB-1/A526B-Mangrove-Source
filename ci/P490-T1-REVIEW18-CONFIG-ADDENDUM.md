# P490 Review18 config audit correction (NO FLASH; new Claude review required)

Approved but failed commit: f61011bdab22f3d2cfe45ba0fb12efb0632a16ee.
Run 47334488343 job 145046393299: scope, production config, object compile, complete vmlinux link, link evidence upload, exact PERF1 archive authentication and byte-for-byte prior link config comparison all PASS. Native Image OBJCOPY succeeded. Packaging stopped at 2026-12-04 12:52:53 UTC with unapproved config delta. No package uploaded. The original allowlist omitted three deterministic Kconfig consequences already present in the previously authenticated probe configuration.

## Exact semantic config delta (10 entries)
| Symbol | Before | After | Evidence |
|---|---|---|---|
| SLIMBUS | n | y | T1 core |
| SLIM_QCOM_NGD_CTRL | absent | y | T1 controller |
| SLIM_QCOM_CTRL | absent | n | unrelated controller disabled |
| QCOM_BAM_DMA | n | y | T1 provider |
| OF_DYNAMIC | absent | y | selected by A52_NGD_LEGACY |
| A52_NGD_LEGACY | absent | y | T1 adapter |
| A52_BTFM_T1 | absent | y | T1 codec |
| SPI_DYNAMIC | absent | y | drivers/spi/Kconfig:1050-1051 def_bool ACPI || OF_DYNAMIC || SPI_SLAVE |
| MFD_WCD934X | absent | n | drivers/mfd/Kconfig:2070-2076 depends on SLIMBUS |
| SND_SOC_WCD9335 | absent | n | sound/soc/codecs/Kconfig:1449-1453 depends on SLIMBUS |

SPI was already y, ACPI and SPI_SLAVE remain n. OF_DYNAMIC is the reason for SPI_DYNAMIC. No new SPI controller/codec selection. However, this is a real change to generic SPI behavior: drivers/spi/spi.c:604-608 checks controller registration on device add; :2902-2903 and :2934-2935 serialize unregister against addition. spi_init registers the OF reconfiguration notifier (:4229-4260); :4104-4156 checks whether the parent is an actual SPI controller before creating a device; removal finds an actual SPI device. The A52 graph uses SoC/NGD parents, not SPI controllers. No intended SPI device changes. No-knob baseline equivalence remains a hardware test, not an absolute source-level claim. These infrastructure effects must be reviewed and not described as inert in every possible code path.

## Correction
Only packaging script, workflow trigger paths, and this addendum changed. No driver code, production config/manifest, DTB, firmware, audio routing, FUSE, or ICE changes. Exact ten-entry semantic delta required (not subset), exact transitions individually checked. Existing byte-for-byte comparison against SHA-authenticated prior linked configuration remains in force. No broad allowance, no new enabled Kconfig choices beyond the observed and explained dependency. New package must still pass every template, marker, symbol, config, hash and repack gate. The previous conditional GO is void because the approved workflow failed and source commit changed. Submit new package and this addendum for Claude review before flash. Rollback PERF1 unchanged.
