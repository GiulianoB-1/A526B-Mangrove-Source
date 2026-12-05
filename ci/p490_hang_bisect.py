#!/usr/bin/env python3
"""Review17 diagnostic boot package. Authenticate exact verified PERF1 template."""
import difflib, gzip, hashlib, json, re, struct, subprocess, zipfile
from pathlib import Path
from p480_boot_repack import align, calculate_boot_id, parse_boot

PERF = "5d71e196afcb9b22491114c9520528a9daa99609"
PERF_ZIP = "723b5dc8f7f8baa95c657bd7213ea5072f824b8ef018089ed27efa21e4911a8a"
PERF_BOOT = "d759bb6583f7a74e68746d74b52e8872bd72d3b5de052d0654d211620f87cd22"
PERF_IMAGE = "d1f38d1fe961caf97e9916dc86d4c3cdc503e08c98663294ab436426ce80da9a"
PERF_CONFIG = "d7abb7e19a44fae577b2e9a5f2665cb6799356a00ee218ad2999931b35f769da"
LINK_ZIP = "b28f89f778dfc1fd0b5e6285d4337ff2e3613c858b8544ea516c6a9f1c2ee5de"
LINK_COMMIT = "847e92b0599eb160eac63c6cc83726193d1d2140"
import sys
from collections import Counter
VAR=sys.argv[1]
ROOT=Path.cwd()
SRC=Path(sys.argv[2]).resolve()
OUT=Path(sys.argv[3]).resolve()
T1="f43cd02e5ac530e066c2bb130eb22d1de7734197"
A="fa144aff00dfb1647d7ed9a3b5d80c15e5fe7469"
T1ZIP="bae7d3b381ca566680ef98d1653499ecfd3b9dce56ae8549716811827593dc07"
T1BOOT="7b52a744d309965b9befb42400914b81021590e9a468eb532050cbdd542a2d66"
T1IMAGE="8de91881590ec955090660234c683a418302f2d99ba8875228c9c7e28a41c133"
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

def members(z, names):
    checked={}
    for l in z.read("SHA256SUMS").decode().splitlines():
        h,n=l.split(maxsplit=1)
        n=n.lstrip("*").removeprefix("./")
        req(n not in checked and sha(z.read(n))==h,"archive member "+n)
        checked[n]=h
    req(set(names)<=checked.keys(),"required archive members")
    return {n:z.read(n) for n in names}
def read_arm64_image_header(image):
    req(len(image)>=64 and image[56:60]==b"ARMd","arm64 Image magic")
    offset,size,flags=struct.unpack_from("<QQQ",image,8)
    req(size>0,"zero arm64 image_size")
    return dict(file_bytes=len(image),header_image_size=size,text_offset=offset,flags=flags,sha256=sha(image))
def initcalls(smap):
    # Retain registration entries, not function names guessed from source.
    return [l.decode() for l in smap.splitlines() if re.search(rb"\s__initcall_(?!start$|end$|[0-9]+_start$)[^\s]+$",l)]
def counts(ls):
    return Counter(l.split()[-1] for l in ls)
def evidence():
    with auth("perf",15328143547,46308373870,PERF,PERF_ZIP) as z:
        x=members(z,["P491-PERF1.boot.img",".config","System.map","P491-PERF1-provenance.json"])
    with auth("t1",15847245404,47340111694,T1,T1ZIP) as z:
        y=members(z,["P490-BTA1-T1-DO-NOT-FLASH.boot.img","Image",".config","System.map","P490-T1-provenance.json"])
    req(sha(x["P491-PERF1.boot.img"])==PERF_BOOT,"PERF1 boot")
    req(sha(y["P490-BTA1-T1-DO-NOT-FLASH.boot.img"])==T1BOOT,"T1 boot")
    bp=parse_boot(x["P491-PERF1.boot.img"]);bt=parse_boot(y["P490-BTA1-T1-DO-NOT-FLASH.boot.img"])
    ip=gzip.decompress(bp["kernel"]);it=gzip.decompress(bt["kernel"])
    req(sha(ip)==PERF_IMAGE and sha(it)==T1IMAGE and it==y["Image"],"exact native payloads")
    req(sha(x[".config"])==PERF_CONFIG,"PERF1 config")
    req(json.loads(y["P490-T1-provenance.json"])["source_commit"]==T1,"T1 provenance")
    req(all(bp[k]==bt[k] for k in ("cmdline","dtb","ramdisk","second","recovery_dtbo")),"T1 template invariants")
    pkg=Path("package");pkg.mkdir(exist_ok=True)
    ep,et=initcalls(x["System.map"]),initcalls(y["System.map"])
    req(ep and et,"initcall extraction")
    for n,ls in [("PERF1",ep),("T1",et)]:
        (pkg/(n+"-initcalls.txt")).write_text("\n".join(ls)+"\n")
    added=counts(et)-counts(ep);removed=counts(ep)-counts(et)
    (pkg/"initcall-delta.json").write_text(json.dumps({"added":dict(added),"removed":dict(removed)},indent=2)+"\n")
    data={"PERF1":read_arm64_image_header(ip),"T1":read_arm64_image_header(it),"PERF1_boot_sha256":PERF_BOOT,"T1_boot_sha256":T1BOOT,"PERF1_compressed_kernel_bytes":len(bp["kernel"]),"T1_compressed_kernel_bytes":len(bt["kernel"]),"boot_partition_bytes":len(x["P491-PERF1.boot.img"]),"cmdline_header":bp["cmdline"],"builtin_cmdline":config(x[".config"])["CMDLINE"],"panic_config":{k:config(x[".config"]).get(k) for k in ("PANIC_ON_OOPS","PANIC_ON_OOPS_VALUE","PANIC_TIMEOUT","CMDLINE_EXTEND")},"initcall_counts":{"PERF1":len(ep),"T1":len(et)},"added_initcalls":dict(added),"removed_initcalls":dict(removed),"flash_authorized":False}
    req(config(x[".config"])["CMDLINE"]==config(y[".config"])["CMDLINE"],"cmdline config drift")
    (pkg/"original-image-evidence.json").write_text(json.dumps(data,indent=2,sort_keys=True)+"\n")
    print(json.dumps(data,indent=2,sort_keys=True))
if VAR=="evidence":
    evidence()
    sys.exit(0)
req(VAR=="A7","variant")
expected="ad8f45ca1fc137ae3e7415891152cbe24d610f52"
req(subprocess.check_output(["git","-C",str(SRC),"rev-parse","HEAD"]).decode().strip()==expected,"source identity")
req(not subprocess.check_output(["git","-C",str(SRC),"status","--porcelain","--untracked-files=no"]).strip(),"tracked source clean")
old=git("show",PERF+":ci/build.config")
req(sha(old)==PERF_CONFIG and old==(SRC/"ci/build.config").read_bytes(),"verified baseline config")
new=(OUT/".config").read_bytes()
a,b=config(old),config(new)
delta={k:(a.get(k),b.get(k)) for k in a.keys()|b.keys() if a.get(k)!=b.get(k)}
allowed={"OF_DYNAMIC":(None,"y"),"SPI_DYNAMIC":(None,"y")}
req(delta==allowed,"unexpected config delta "+repr(delta))
with auth("a",15875690007,47393750268,"910869cc899047d3439c9d00f1ecba0fa4d92b81","31aa70c41585ce5899c86ad01999565e7c47aa089f732a3850cfacdadab87862") as z:
    prior=members(z,[".config","provenance.json"])
req(json.loads(prior["provenance.json"])["source_commit"]==A,"A source pin")
req(new==prior[".config"],"A7 config must be byte-identical to A")
with auth("a2",15878034038,47399877821,"d0e429d21d7b37a6936cfac5962c431f45d2c2c6","e7c66a482499f87d54680fde26f0a69fb74b179e17737630a07d6bba0a038a36") as z:
    prior_a2=members(z,[".config","provenance.json"])
req(json.loads(prior_a2["provenance.json"])["source_commit"]=="1f9bfce57b1d99af30372265ef95d2ff92b126dd","A2 source pin")
req(new==prior_a2[".config"],"A7 config must be byte-identical to A2")
for k in ("QCOM_RPROC_COMMON","QCOM_QMI_HELPERS","DMA_ENGINE","DMA_VIRTUAL_CHANNELS","OF_KOBJ","SECURITY_SELINUX","P479_H4","BLK_INLINE_ENCRYPTION_FALLBACK","SPI"):
    req(a.get(k)==b.get(k)=="y","baseline dependency "+k)
req(b.get("OF_OVERLAY")=="n" and b.get("ACPI")=="n" and b.get("SPI_SLAVE")=="n","baseline policy")
if VAR=="B":
    req(b.get("OF_DYNAMIC") in (None,"n") and b.get("SPI_DYNAMIC") in (None,"n"),"dynamic OF must be off")
req(b.get("A52_NGD_LEGACY") in (None,"n") and b.get("A52_BTFM_T1") in (None,"n"),"adapter must be disabled")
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
native=(OUT/"arch/arm64/boot/Image").read_bytes()
smap=(OUT/"System.map").read_bytes()

for m in (b"P479 H4 CABLE type=",b"P487 SB ctl="):
    req(m in native,"baseline marker "+repr(m))
for m in (b"P490 T1_ENABLE rc=",b"P490 BTFM_CODEC_REGISTER rc=",b"P490 NGD_ADAPTER rc="):
    req(m not in native,"adapter marker present "+repr(m))
req(b"P490 NGD_QMI power=on rc=" not in native,"P490 transport in A7")
req(b"Bad of_node_put" in native,"original OF refcount diagnostic absent")
req(b"A52 OF_STATIC_PUT_BLOCKED %pOF caller=%pS" not in native,"A2 unsafe printk still linked")
req(b"A52 OF_STATIC_PUT_BLOCKED slot=%d node=%pOF caller=%pS refs=%u" in native,"A7 deferred report marker absent")
req(b"a52_of_blocked" in native,"A7 proc name absent")
req(re.search(rb"\sa52_of_blocked_show$",smap,re.M),"A7 report function absent")
req(re.search(rb"\sof_node_put$",smap,re.M),"of_node_put not linked")
compressed=subprocess.run(["gzip","-n","-c"],input=native,capture_output=True,check=True).stdout
boot_header=bytearray(p["header_page"])
struct.pack_into("<I",boot_header,8,len(compressed))
boot_header[576:608]=calculate_boot_id(parts(compressed,p))
out=bytearray(boot_header)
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
name="P490-BISECT-"+VAR+"-DO-NOT-FLASH.boot.img"
(pkg/name).write_bytes(out)
(pkg/"Image").write_bytes(native)
(pkg/".config").write_bytes(new)
(pkg/"PERF1.config").write_bytes(old)
(pkg/"System.map").write_bytes(smap)
(pkg/"config.diff").write_text("".join(difflib.unified_diff(old.decode().splitlines(True),new.decode().splitlines(True),fromfile="PERF1/.config",tofile=VAR+"/.config")))
(pkg/"config-changes.json").write_text(json.dumps(delta,indent=2,sort_keys=True)+"\n")
(pkg/"initcalls.txt").write_text("\n".join(initcalls(smap))+"\n")
(pkg/"kernel-build.txt").write_text(banner+"\n")
(pkg/"README-DO-NOT-FLASH.txt").write_text("Diagnostic bisect "+VAR+". NO FLASH until Claude review. No hardware validation. Original T1 and verified PERF1 preserved.\n")
(pkg/"P490-A7-OFDYN1.md").write_bytes(Path("ci/P490-A7-OFDYN1.md").read_bytes())
(pkg/"A2-to-A7.diff").write_bytes(git("diff","1f9bfce57b1d99af30372265ef95d2ff92b126dd",expected,"--","drivers/of/dynamic.c"))
report=dict(variant=VAR,source_commit=expected,ci_commit=git("rev-parse","HEAD").decode().strip(),template_commit=PERF,template_artifact_id=15328143547,template_archive_sha256=PERF_ZIP,template_boot_sha256=PERF_BOOT,boot_sha256=sha(out),image_sha256=sha(native),image_header=read_arm64_image_header(native),compressed_kernel_bytes=len(compressed),config_sha256=sha(new),system_map_sha256=sha(smap),kernel_banner=banner,kernel_build_time=timestamp.group(),flash_authorized=False,hardware_validated=False,invariants=invariants,config_delta=delta,bisect_a_source=A,bisect_a_artifact_id=15875690007,bisect_a_config_sha256=sha(prior[".config"]),config_identical_to_A=True,config_identical_to_A2=True,bisect_a2_artifact_id=15878034038,bisect_a2_source="1f9bfce57b1d99af30372265ef95d2ff92b126dd",report_path="/proc/a52_of_blocked")
(pkg/"provenance.json").write_text(json.dumps(report,indent=2,sort_keys=True)+"\n")
print(json.dumps(report,indent=2,sort_keys=True))
