#!/usr/bin/env python3
"""Finalize the exact same staged boot already verified by the existing P479 audits."""
import argparse, gzip, hashlib, json, subprocess
from pathlib import Path
from p480_boot_repack import parse_boot

BASE = "e9ecfbc65434a673c4b5bdc6b8be3db01a0f6f85"
p = argparse.ArgumentParser()
p.add_argument("--variant", choices=["P487-SPK5"], required=True)
p.add_argument("--source", required=True)
args = p.parse_args()
pkg = Path("package/A3C")
staged = pkg / "MANGROVE-P487-STAGED-A3C-HLT.boot.img"
native = Path("out_A3C/arch/arm64/boot/Image").read_bytes()
data = staged.read_bytes()
boot = parse_boot(data)
meta = json.loads(Path("ci/P479-boot-provenance.json").read_text())
proof = json.loads((pkg / "P480-A3C-init-order-repack.json").read_text())
strings = json.loads((pkg / "P480-A3C-strings-proof.json").read_text())
def sha(value):
    return hashlib.sha256(value).hexdigest()
def git(*argv):
    return subprocess.check_output(["git", *argv], text=True).strip()

assert git("rev-parse", "HEAD") == args.source
subprocess.run(["git", "merge-base", "--is-ancestor", BASE, args.source], check=True)
changed = git("diff", "--name-only", BASE, args.source).splitlines()
assert all(proof["invariants"].values()) and proof["flash_authorized"] is False
assert strings["A3C_image_matches_compiled_Image"] and strings["flash_authorized"] is False
assert sha(data) == proof["repacked_boot_sha256"]
assert gzip.decompress(boot["kernel"]) == native
assert boot["cmdline"] == meta["cmdline"] == proof["repacked_cmdline"]
assert sha(boot["dtb"]) == meta["original_boot_dtb_sha256"]
assert sha(boot["ramdisk"]) == meta["original_ramdisk_sha256"]
assert "nohlt" not in boot["cmdline"].split()
assert "androidboot.selinux=permissive" not in boot["cmdline"].split()
assert 'return "TAS_PROBE_FAILED";' in Path("drivers/soc/qcom/p472_tg_audio/a3c/kona.c").read_text()
assert "static bool autostart = true;" in Path("drivers/a52_447/a52_autostart.c").read_text()
cfg = (pkg / ".config").read_text().splitlines()
assert "CONFIG_P480_A3C=y" in cfg
assert "CONFIG_SND_SOC_TAS256x=y" in cfg
assert "CONFIG_MMC_SDHCI_MSM=y" in cfg
assert "CONFIG_MMC_CQHCI=y" in cfg
assert b"P487 TAS PROBE_POWER addr=" in native and b"shutdown=1" in native
src = Path("drivers/soc/qcom/p472_tg_audio/a3b/asoc/codecs/tas256x/os_layer/src/tas256x-regmap.c").read_text()
assert "static bool p487_tas_enabled = true;" in src
probe = src.split("static int tas256x_i2c_probe(", 1)[1].split("static int tas256x_i2c_remove(", 1)[0]
for required in ("tas256x_register_codec(", "register_tas256x_reset_func(", "p487_tas_component_ready"):
    assert required in probe, required
assert "tas256x_register_misc(" not in probe
for marker in (b"P487 TAS IV_PORT 0x1017", b"P487 TAS STREAM", b"P487 TAS CALIB_UNWIND", b"P487 TAS IRQ", b"TAS_PROBE_FAILED", b"P487 DPCM_BE", b"P487 MI2S_CLK", b"P487 MI2S_START_FAIL", b"P487 TAS IV_PORT 0x1017 %s ack", b"P487 ADM_MAP fe="):
    assert marker in native, marker
codec = Path("drivers/soc/qcom/p472_tg_audio/a3b/asoc/codecs/tas256x/os_layer/src/tas256x-codec.c").read_text()
assert "p487_playback_authorized" in codec and "tas25xx_send_algo_calibration" in codec
assert "CONFIG_SEC_SND_PRIMARY=y" in cfg
assert "CONFIG_AUDIO_QGKI=y" not in cfg
assert "CONFIG_SEC_SND_ADAPTATION=y" not in cfg
for marker in (b"P487 PCMNUM dev=", b"P487 APPCFG dev=", b"KONA Media11", b"ADAPTATION Hostless", b"Audio Stream %d App Type Cfg", b"Audio Stream Capture %d App Type Cfg"):
    assert marker in native, marker
runtime = [x for x in changed if not x.startswith(("ci/", ".github/"))]
assert set(runtime) == {"drivers/soc/qcom/p472_tg_audio/a3c/msm-pcm-routing-v2.c", "drivers/soc/qcom/p472_tg_audio/a3c/p480_adm_compat.h", "drivers/soc/qcom/p472_tg_audio/a3c/msm-pcm-q6-v2.c"}, runtime
assert git("diff", BASE, args.source, "--", "ci/build.config", "ci/build-manifest.json") == ""
for marker in (b"P487 SB ctl=", b"SB RX Volume", b"SB enable", b"SB rotation", b"SB flatmotion", b"SB FM RX Volume", b"P487 APPCFG register rc="):
    assert marker in native, marker
assert "if (fedai_id != 0)" not in Path("drivers/soc/qcom/p472_tg_audio/a3c/p480_adm_compat.h").read_text()
(pkg / "P487-SPK5-runtime.diff").write_bytes(subprocess.check_output(["git", "diff", BASE, args.source, "--", *runtime]))
assert not any(x.endswith((".dts", ".dtsi", ".dtb", ".dtbo")) for x in changed)
out = pkg / (args.variant + ".boot.img")
staged.rename(out)
assert sha(out.read_bytes()) == sha(data)
(pkg / (args.variant + "-cmdline.diff")).write_text("")
(pkg / (args.variant + "-source.diffstat.txt")).write_text(git("diff", "--stat", BASE, args.source) + "\n")
(pkg / "review6-provenance.json").write_text(json.dumps({
    "variant": args.variant, "base_commit": BASE, "source_commit": args.source,
    "boot_sha256": sha(data), "kernel_sha256": sha(native),
    "dtb_sha256": sha(boot["dtb"]), "ramdisk_sha256": sha(boot["ramdisk"]),
    "staged_cmdline": meta["cmdline"], "candidate_cmdline": boot["cmdline"],
    "cmdline_diff": [], "unchanged_from_same_build_staged_boot": True,
    "changed_files": changed, "flash_authorized": False
}, indent=2) + "\n")
(pkg / "README-DO-NOT-FLASH.txt").write_text(args.variant + ": SPK5 candidate only. NO FLASH UNTIL CLAUDE REVIEWS. No hardware validation claimed.\n")
print(args.variant, sha(data), "PACKAGE_PROOF_PASS_NO_FLASH")
