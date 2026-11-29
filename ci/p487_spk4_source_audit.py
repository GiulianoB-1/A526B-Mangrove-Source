#!/usr/bin/env python3
"""Fail-closed SPK4 source scope and TG PCM ABI checks."""
import subprocess, hashlib, json, re
from pathlib import Path

BASE = "4fce2f915cd6f48e1e1127de2deadf1212edce37"
P = "drivers/soc/qcom/p472_tg_audio/a3c/"
def git(*args):
    return subprocess.check_output(["git", *args], text=True)
changed = set(git("diff", "--name-only", BASE, "HEAD").splitlines())
runtime = {x for x in changed if not x.startswith(("ci/", ".github/"))}
assert runtime == {P+"kona.c", P+"msm-pcm-q6-v2.c", "drivers/soc/qcom/Kconfig", "include/sound/soc.h", "sound/soc/soc-core.c"}, runtime
old = git("show", BASE + ":ci/build.config")
new = Path("ci/build.config").read_text()
assert new == old.replace("CONFIG_P480_A3C=y\n", "CONFIG_P480_A3C=y\nCONFIG_SEC_SND_PRIMARY=y\n")
assert hashlib.sha256(new.encode()).hexdigest() == json.loads(Path("ci/build-manifest.json").read_text())["kernel_config_sha256"]
assert "CONFIG_AUDIO_QGKI=y" not in new and "CONFIG_SEC_SND_ADAPTATION=y" not in new
kona = Path(P+"kona.c").read_text()
core = Path("sound/soc/soc-core.c").read_text()
pcm = Path(P+"msm-pcm-q6-v2.c").read_text()
assert "card->p487_stable_pcm_ids = true;" in kona
assert "rtd->num\t= num;" in core and "card->num_rtd++;" in core
assert "dai_link == &card->dai_link[idx]" in core
assert "card->num_links = used;" not in kona
assert "card->dai_link[kept++]" not in kona
assert kona.count("link->ignore = 1;") == 4
assert "MSM_DAILINK_NAME(Compress3)" not in kona
assert "MSM_DAILINK_NAME(Media11)" in kona and '"MultiMedia11"' in kona
slot = kona.split("hw:x,40: TG Samsung adaptation is not ported.",1)[1].split("};",1)[0]
assert '"ADAPTATION Hostless"' in slot and ".ignore = 1" in slot and ".no_pcm = 1" in slot
assert "P487 PCMNUM dev=" in kona
assert "P487 APPCFG dev=" in pcm and "uinfo->count = 128;" in pcm
assert ".private_value = rtd->dai_link->id" in pcm and ".device = pcm->device" in pcm
assert "snd_soc_add_component_controls(component, &ctl, 1)" in pcm
assert "msm_pcm_routing_reg_stream_app_type_cfg(kcontrol->private_value" in pcm
assert "msm_pcm_routing_get_stream_app_type_cfg(kcontrol->private_value" in pcm
assert "snd_pcm_add_usr_ctls(" not in pcm
assert "CONFIG_SEC_SND_PRIMARY" in Path(P+"msm_dailink.h").read_text()
assert "#ifndef CONFIG_SEC_SND_PRIMARY" in Path(P+"msm-dai-fe.c").read_text()
print("SPK4 exact source and TG PCM ABI checks PASS; NO FLASH")
