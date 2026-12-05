#!/usr/bin/env python3
"""Review17 diagnostic boot package. Authenticate exact verified PERF1 template."""
import difflib, gzip, hashlib, json, os, re, struct, subprocess, zipfile
from pathlib import Path
from p480_boot_repack import align, calculate_boot_id, parse_boot

PERF = "5d71e196afcb9b22491114c9520528a9daa99609"
PERF_ZIP = "723b5dc8f7f8baa95c657bd7213ea5072f824b8ef018089ed27efa21e4911a8a"
PERF_BOOT = "d759bb6583f7a74e68746d74b52e8872bd72d3b5de052d0654d211620f87cd22"
PERF_IMAGE = "d1f38d1fe961caf97e9916dc86d4c3cdc503e08c98663294ab436426ce80da9a"
PERF_CONFIG = "d7abb7e19a44fae577b2e9a5f2665cb6799356a00ee218ad2999931b35f769da"
B_ZIP = "434c306e44ab731fd5eaa391177d02de483a8b4c24f09b4a10a0e2e02ea53d04"
B_CI = "910869cc899047d3439c9d00f1ecba0fa4d92b81"
B_SOURCE = "f43cd02e5ac530e066c2bb130eb22d1de7734197"
ALLOWED = {
    "SLIMBUS": ("n", "y", "native SLIMbus core"),
    "SLIM_QCOM_NGD_CTRL": (None, "y", "native NGD transport"),
    "SLIM_QCOM_CTRL": (None, "n", "newly visible unrelated controller remains disabled"),
    "QCOM_BAM_DMA": ("n", "y", "native BAM provider"),
    "MFD_WCD934X": (None, "n", "drivers/mfd/Kconfig: depends on SLIMBUS; visible but remains disabled"),
    "SND_SOC_WCD9335": (None, "n", "sound/soc/codecs/Kconfig: depends on SLIMBUS; visible but remains disabled"),
    "A52_NGD_LEGACY": (None, "y", "one-shot runtime adapter"),
    "A52_BTFM_T1": (None, "y", "physical WCN3990 diagnostic"),
}
def sha(b): return hashlib.sha256(b).hexdigest()
def git(*args): return subprocess.check_output(["git", *args])
def req(ok, reason):
    if not ok: raise SystemExit("P490 package BLOCKED: " + reason)
def auth(name, aid, run, commit, digest):
    p = Path("inputs") / (name + ".zip")
    m = json.loads((p.with_suffix(".json")).read_text())
    req(sha(p.read_bytes()) == digest, name + " archive SHA")
    req(m["id"] == aid and m["digest"] == "sha256:" + digest and not m["expired"], name + " metadata")
    req(m["workflow_run"]["id"] == run and m["workflow_run"]["head_sha"] == commit, name + " source")
    z = zipfile.ZipFile(p)
    req(len(z.namelist()) == len(set(z.namelist())), name + " duplicate archive members")
    return z
def config(b):
    d = {}
    for l in b.decode().splitlines():
        m = re.fullmatch(r"CONFIG_([A-Za-z0-9_]+)=(.*)", l)
        n = re.fullmatch(r"# CONFIG_([A-Za-z0-9_]+) is not set", l)
        if m: d[m[1]] = m[2]
        elif n: d[n[1]] = "n"
    return d
req(git("rev-parse", "verified/perf1-zram^{commit}").decode().strip() == PERF, "verified tag drift")
req(subprocess.run(["git","merge-base","--is-ancestor",PERF,"HEAD"]).returncode == 0, "PERF1 ancestry")
old = git("show", PERF + ":ci/build.config")
req(sha(old) == PERF_CONFIG and old == Path("ci/build.config").read_bytes(), "verified production config")
new = Path("out_probe/.config").read_bytes()
with auth("b",15872594199,47393750268,B_CI,B_ZIP) as z:
    bcfg=z.read(".config")
    bproof=json.loads(z.read("provenance.json"))
    req(bproof["source_commit"]==B_SOURCE and bproof["config_sha256"]==sha(bcfg),"B config provenance")
    req(bproof["variant"]=="B" and not bproof["flash_authorized"],"B variant")
    expected=bcfg.replace(b"# CONFIG_A52_NGD_LEGACY is not set\n",b"CONFIG_A52_NGD_LEGACY=y\nCONFIG_A52_BTFM_T1=y\n")
    req(expected!=bcfg and new==expected,"config differs from B beyond exact two adapter symbols")
a,b = config(old),config(new)
delta = {k:(a.get(k),b.get(k)) for k in a.keys() | b.keys() if a.get(k)!=b.get(k)}
req(set(delta) == set(ALLOWED), "unexpected or missing config delta: " + repr(delta))
for k,(before,after) in delta.items():
    want_before,want_after,_ = ALLOWED[k]
    req(before == want_before and after == want_after, "unexpected config transition " + k)
for k,(_,after,_) in ALLOWED.items():
    req(b.get(k)==after, "required config state "+k)
for k in ("QCOM_RPROC_COMMON","QCOM_QMI_HELPERS","DMA_ENGINE","DMA_VIRTUAL_CHANNELS","OF_KOBJ","SECURITY_SELINUX","P479_H4","BLK_INLINE_ENCRYPTION_FALLBACK"):
    req(a.get(k)==b.get(k)=="y", "baseline dependency "+k)
req(b.get("OF_OVERLAY")=="n" and b.get("OF_DYNAMIC") in (None,"n") and b.get("SPI_DYNAMIC") in (None,"n"), "dynamic OF/SPI/overlay must stay off")
req(a.get("SPI")==b.get("SPI")=="y", "existing SPI framework")
req(a.get("ACPI")==b.get("ACPI")=="n" and a.get("SPI_SLAVE")==b.get("SPI_SLAVE")=="n", "no unrelated SPI_DYNAMIC cause")
with auth("perf",15328143547,46308373870,PERF,PERF_ZIP) as z:
    sums = {}
    for line in z.read("SHA256SUMS").decode().splitlines():
        h,n = line.split(maxsplit=1)
        n = n.lstrip("*").removeprefix("./")
        req(n not in sums and sha(z.read(n)) == h, "template member "+n)
        sums[n] = h
    req({"P491-PERF1.boot.img",".config","P491-PERF1-provenance.json"} <= sums.keys(), "required template members")
    source=z.read("P491-PERF1.boot.img")
    proof=json.loads(z.read("P491-PERF1-provenance.json"))
    req(z.read(".config")==old,"template config")
req(sha(source)==PERF_BOOT==proof["boot_sha256"],"verified boot pin")
p=parse_boot(source)
meta=json.loads(Path("ci/P479-boot-provenance.json").read_text())
req(len(source)==meta["original_boot_size"]==100663296 and p["page_size"]==4096 and p["header_version"]==2 and p["recovery_dtbo_size"]==0,"container")
req(p["cmdline"]==proof["cmdline"]==meta["cmdline"],"cmdline")
req(not any(x=="nohlt" or x.startswith("nohlt=") for x in p["cmdline"].split()),"nohlt")
req(sha(p["dtb"])==proof["dtb_sha256"]==meta["original_boot_dtb_sha256"],"DTB")
req(sha(p["ramdisk"])==proof["ramdisk_sha256"]==meta["original_ramdisk_sha256"],"ramdisk")
req(sha(gzip.decompress(p["kernel"]))==PERF_IMAGE==proof["kernel_sha256"],"PERF1 Image")
req(not any(source[align(p["end_offset"],p["page_size"]):]),"unknown trailer")
def parts(kernel, boot):
    return [(kernel,len(kernel))]+[(boot[k],len(boot[k])) for k in ("ramdisk","second","recovery_dtbo","dtb")]
req(p["id"]==calculate_boot_id(parts(p["kernel"],p)),"PERF1 boot ID")
native=Path("out_probe/arch/arm64/boot/Image").read_bytes()
smap=Path("out_probe/System.map").read_bytes()
markers=["P490 T1_ENABLE rc=","P490 NGD_WRAPPER rc=","P490 BAM_FILTER client=","P490 NGD_PROBE rc=","P490 NGD_QMI power=on rc=","P490 NGD_QMI power=off rc=","P490 NGD_HWVER=","P490 BAM_HW rev=","P490 NGD_PIPES rx=","P490 BAM_PROBE ee=","P490 NGD_DMA sid=0x1026 cb=","P490 NGD_TRANSPORT_REGISTER rc=","P490 SLIM_ENUM ea=","P490 BTFM_HW_REV msb=","P490 BTFM_PROBE rc=","P490 BTFM_CODEC_REGISTER rc=","P490 SLIM_TEST rc=","P490 NGD_REMOTE_LOST retain_dma=1","P490 BAM_QUARANTINE retain_dma=1","P479 H4 CABLE type=","P487 SB ctl="]
for m in markers: req(m.encode() in native,"linked marker "+m)
symbols=["a52_ngd_legacy_init","a52_bt_t1_enabled","a52_bt_power_is_on","a52_ngd_register_driver","qcom_bam_a52_register","a52_btfm_register_driver","a52_btfm_slim_test","qcom_bam_a52_quarantine"]
req(b"P490 NGD_ADAPTER rc=" not in native,"old OF adapter linked")
req(not re.search(rb"\\s(?:of_changeset_apply|of_changeset_revert|of_changeset_attach_node)$",smap,re.M),"dynamic OF API linked")
for s in symbols: req(re.search(rb"\s"+s.encode()+rb"(?:\.[^\s]+)?$",smap,re.M),"linked symbol "+s)
compressed=subprocess.run(["gzip","-n","-c"],input=native,capture_output=True,check=True).stdout
header=bytearray(p["header_page"])
struct.pack_into("<I",header,8,len(compressed))
header[576:608]=calculate_boot_id(parts(compressed,p))
out=bytearray(header)
for payload,_ in parts(compressed,p):
    out.extend(payload)
    out.extend(b"\0"*(align(len(out),p["page_size"])-len(out)))
req(len(out)<=len(source),"partition capacity")
out.extend(b"\0"*(len(source)-len(out)))
q=parse_boot(bytes(out))
invariants={
    "partition_size":len(out)==len(source),
    "header_except_size_and_id":q["header_page"][:8]==p["header_page"][:8] and q["header_page"][12:576]==p["header_page"][12:576] and q["header_page"][608:]==p["header_page"][608:],
    **{k:q[k]==p[k] for k in ("cmdline","ramdisk","dtb","second","recovery_dtbo")},
    "exact_native_Image":gzip.decompress(q["kernel"])==native,
    "boot_id":q["id"]==calculate_boot_id(parts(q["kernel"],q)),
    "zero_trailer":not any(out[align(q["end_offset"],q["page_size"]):]),
}
req(all(invariants.values()),str(invariants))
banners={x.decode("ascii",errors="replace") for x in re.findall(rb"Linux version 5\.10[^\x00\n\r]{1,600}",native) if re.search(rb"\b(?:Mon|Tue|Wed|Thu|Fri|Sat|Sun) (?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)\s+\d{1,2} \d\d:\d\d:\d\d ",x)}
req(len(banners)==1,"kernel banner")
banner=next(iter(banners))
timestamp=re.search(r"\b(?:Mon|Tue|Wed|Thu|Fri|Sat|Sun) (?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)\s+\d{1,2} \d\d:\d\d:\d\d (?:[A-Z]+ )?\d{4}",banner)
req(timestamp is not None,"kernel build time")
pkg=Path("package");pkg.mkdir(exist_ok=True)
(pkg/"Image").write_bytes(native)
(pkg/"P490-BTA1-T1-NO-OF-DO-NOT-FLASH.boot.img").write_bytes(out)
(pkg/".config").write_bytes(new)
(pkg/"PERF1.config").write_bytes(old)
(pkg/"System.map").write_bytes(smap)
(pkg/"P490-T1-config.diff").write_text("".join(difflib.unified_diff(old.decode().splitlines(True),new.decode().splitlines(True),fromfile="PERF1/.config",tofile="T1/.config")))
(pkg/"config-changes.json").write_text(json.dumps({k:{"before":v[0],"after":v[1],"reason":ALLOWED[k][2]} for k,v in sorted(delta.items())},indent=2)+"\n")
(pkg/"linked-markers.txt").write_text("\n".join(markers)+"\n")
(pkg/"linked-symbols.txt").write_text("\n".join(l.decode() for l in smap.splitlines() if any(re.search(rb"\s"+s.encode()+rb"(?:\.[^\s]+)?$",l) for s in symbols))+"\n")
(pkg/"kernel-build.txt").write_text(banner+"\n")
commit=git("rev-parse","HEAD").decode().strip()
req(commit=="b3fa8bcc802777a2de49e64664b59b745d3aba01","Review22 approved source pin")
req(not git("status","--porcelain","--untracked-files=no").strip(),"approved tracked source clean")
manifest=json.loads(Path("ci/build-manifest.json").read_text())
req(manifest["kernel_config_sha256"]==PERF_CONFIG and manifest["strict"] and not manifest["missing_required"] and not manifest["flash_authorized"],"baseline manifest")
manifest.update(kernel_config_sha256=sha(new),diagnostic_only=True,diagnostic_source_commit=commit,flash_authorized=False)
(pkg/"diagnostic-build-manifest.json").write_text(json.dumps(manifest,indent=2,sort_keys=True)+"\n")
for name in ("P490-T1-REVIEW21.md",):
    (pkg/name).write_bytes((Path("ci")/name).read_bytes())
(pkg/"README-DO-NOT-FLASH.txt").write_text("P490 BTA1-T1 diagnostic only. NO FLASH until Claude approves. No hardware test claimed. Reboot clears one-shot activation; no SSR/removal test.\n")
report=dict(source_commit=commit,ci_commit=os.environ["GITHUB_SHA"],template_commit=PERF,template_artifact_id=15328143547,template_archive_sha256=PERF_ZIP,template_boot_sha256=PERF_BOOT,boot_sha256=sha(out),image_sha256=sha(native),config_sha256=sha(new),system_map_sha256=sha(smap),kernel_banner=banner,kernel_build_time=timestamp.group(),flash_authorized=False,hardware_validated=False,invariants=invariants,production_config_unchanged=True,config_b_reference=B_SOURCE,config_b_archive_sha256=B_ZIP,config_b_sha256=sha(bcfg),dynamic_of_disabled=True)
(pkg/"P490-T1-provenance.json").write_text(json.dumps(report,indent=2,sort_keys=True)+"\n")
print(json.dumps(report,indent=2,sort_keys=True))
