#!/usr/bin/env python3
"""Repack the exact hardware-tested SPK5 boot with the accepted PERF1 Image."""
import difflib
import gzip
import hashlib
import json
import re
import struct
import subprocess
import zipfile
from pathlib import Path
from p480_boot_repack import align, calculate_boot_id, parse_boot

BASE = "8df0d65c6cc2f6b0a3ef6f7996c9e527aec398f6"
SPK = "886394793d68b20b6819db361b27fbc7df280585"
PINS = {
    "spk5": (15325138413, 46297936889, SPK, "14ce29c0cd8855ec3ead75679c7145d3959a10e5145bcaf9a0b2899a0e3f0bef"),
    "perf1": (15328230602, 46303680090, BASE, "b6ca80d3692ff2991b821212d995ff95289b67cd918a1fa794a132a95e5a2af2"),
}
def sha(b):
    return hashlib.sha256(b).hexdigest()
def git(*args):
    return subprocess.check_output(["git", *args])
def req(ok, reason):
    if not ok:
        raise SystemExit("PERF1 package BLOCKED: " + reason)

def read_zip(name):
    aid, run, commit, digest = PINS[name]
    archive = Path("inputs/" + name + ".zip").read_bytes()
    metadata = json.loads(Path("inputs/" + name + ".json").read_text())
    req(sha(archive) == digest, name + " ZIP digest")
    req(metadata["id"] == aid and metadata["digest"] == "sha256:" + digest
        and not metadata["expired"], name + " metadata identity")
    req(metadata["workflow_run"]["id"] == run and metadata["workflow_run"]["head_sha"] == commit,
        name + " workflow identity")
    with zipfile.ZipFile(Path("inputs/" + name + ".zip")) as z:
        members = z.namelist()
        req(len(set(members)) == len(members), name + " duplicate archive entries")
        def read(member):
            req(members.count(member) == 1, name + " missing exact member " + member)
            return z.read(member)
        sums = read("SHA256SUMS")
        checked = set()
        for line in sums.decode().splitlines():
            digest_line, member = line.split(maxsplit=1)
            member = member.lstrip("*").removeprefix("./")
            req(member not in checked and sha(read(member)) == digest_line, name + " member digest " + member)
            checked.add(member)
        names = (["P487-SPK5.boot.img", ".config", "review6-provenance.json"] if name == "spk5"
                 else ["Image", ".config", "System.map", "source-commit.txt"])
        req(set(names) <= checked, name + " required member not checksummed")
        return {member: read(member) for member in names}

req(git("rev-parse", "verified/p487-soundbooster^{commit}").decode().strip() == SPK, "verified tag drift")
req(git("diff", "--name-only", BASE, "HEAD").decode().splitlines() ==
    [".github/workflows/perf1-package.yml", "ci/P491-PERF1-PACKAGE-REVIEW.md", "ci/perf1_package.py"],
    "package-only scope")
req(git("hash-object", "mm/pgsize_migration.c").decode().strip() ==
    "34ed70f73256ba6adba668a1dc32b511194346f9", "ACK source drift")
a, b = read_zip("spk5"), read_zip("perf1")
req(b["source-commit.txt"].decode().strip() == BASE, "PERF1 source commit")
proof = json.loads(a["review6-provenance.json"])
req(proof["source_commit"] == SPK and proof["variant"] == "P487-SPK5"
    and proof["flash_authorized"] is False, "SPK5 package provenance")
source = a["P487-SPK5.boot.img"]
native = b["Image"]
req(sha(source) == proof["boot_sha256"], "SPK5 boot SHA")
old, new = a[".config"], b[".config"]
req(old == git("show", SPK + ":ci/build.config"), "SPK5 pinned config")
req(new == git("show", BASE + ":ci/build.config") == Path("ci/build.config").read_bytes(), "PERF1 pinned config")
manifest = json.loads(Path("ci/build-manifest.json").read_text())
req(manifest["kernel_config_sha256"] == sha(new) and manifest["strict"] is True
    and manifest["flash_authorized"] is False and not manifest["missing_required"], "config manifest")
expected = old.replace(b"# CONFIG_ZSMALLOC is not set\n", b"CONFIG_ZSMALLOC=y\n# CONFIG_ZSMALLOC_STAT is not set\n")
expected = expected.replace(b"# CONFIG_BLK_DEV_UMEM is not set\n", b"CONFIG_ZRAM=y\nCONFIG_ZRAM_WRITEBACK=y\n# CONFIG_ZRAM_MEMORY_TRACKING is not set\n# CONFIG_BLK_DEV_UMEM is not set\n")
expected = expected.replace(b"# CONFIG_CRYPTO_LZO is not set\n", b"CONFIG_CRYPTO_LZO=y\n")
req(new == expected, "unexpected config differences")
diff = "".join(difflib.unified_diff(old.decode().splitlines(True), new.decode().splitlines(True),
                                   fromfile="SPK5/.config", tofile="PERF1/.config"))
req(sum(x.startswith("+") and not x.startswith("+++") for x in diff.splitlines()) == 6, "six additions")
req(sum(x.startswith("-") and not x.startswith("---") for x in diff.splitlines()) == 2, "two replaced disabled lines")
req(re.search(r"^#define\s+COMMAND_LINE_SIZE\s+4096\b",
              Path("arch/arm64/include/uapi/asm/setup.h").read_text(), re.M), "P488 4096 source capacity")
req(b"CONFIG_CMDLINE_EXTEND=y\n" in new and b"CONFIG_BLK_INLINE_ENCRYPTION_FALLBACK=y\n" in new, "P488/ICE policy")
for marker in (b"P487 SB ctl=", b"SB RX Volume", b"SB enable", b"SB rotation", b"SB flatmotion", b"SB FM RX Volume"):
    req(marker in native, "missing SPK5 marker " + repr(marker))
req(re.search(rb"\bzs_malloc$", b["System.map"], re.M), "missing linked allocator")
p = parse_boot(source)
meta = json.loads(Path("ci/P479-boot-provenance.json").read_text())
req(len(source) == meta["original_boot_size"] == 100663296 and p["page_size"] == 4096
    and p["header_version"] == 2 and p["recovery_dtbo_size"] == 0, "boot container")
req(p["cmdline"] == proof["candidate_cmdline"] == meta["cmdline"], "boot header cmdline")
req(not any(w == "nohlt" or w.startswith("nohlt=") for w in p["cmdline"].split()), "nohlt")
req(sha(p["dtb"]) == proof["dtb_sha256"] == meta["original_boot_dtb_sha256"], "DTB pin")
req(sha(p["ramdisk"]) == proof["ramdisk_sha256"] == meta["original_ramdisk_sha256"], "ramdisk pin")
req(sha(gzip.decompress(p["kernel"])) == proof["kernel_sha256"], "SPK5 kernel pin")
req(not any(source[align(p["end_offset"], p["page_size"]):]), "nonzero unknown partition trailer")
def parts(kernel, boot):
    return [(kernel, len(kernel))] + [(boot[k], len(boot[k])) for k in ("ramdisk", "second", "recovery_dtbo", "dtb")]
req(p["id"] == calculate_boot_id(parts(p["kernel"], p)), "SPK5 boot ID")
compressed = subprocess.run(["gzip", "-n", "-c"], input=native, capture_output=True, check=True).stdout
header = bytearray(p["header_page"])
struct.pack_into("<I", header, 8, len(compressed))
header[576:608] = calculate_boot_id(parts(compressed, p))
out = bytearray(header)
for payload, _ in parts(compressed, p):
    out.extend(payload)
    out.extend(b"\0" * (align(len(out), p["page_size"]) - len(out)))
req(len(out) <= len(source), "partition size")
out.extend(b"\0" * (len(source) - len(out)))
q = parse_boot(bytes(out))
invariants = {
    "partition_size": len(out) == len(source),
    "header_except_size_and_id": q["header_page"][:8] == p["header_page"][:8]
        and q["header_page"][12:576] == p["header_page"][12:576]
        and q["header_page"][608:] == p["header_page"][608:],
    "cmdline": q["cmdline"] == p["cmdline"],
    "ramdisk": q["ramdisk"] == p["ramdisk"],
    "dtb": q["dtb"] == p["dtb"],
    "second": q["second"] == p["second"],
    "recovery_dtbo": q["recovery_dtbo"] == p["recovery_dtbo"],
    "exact_accepted_Image": gzip.decompress(q["kernel"]) == native,
    "boot_id": q["id"] == calculate_boot_id(parts(q["kernel"], q)),
    "zero_trailer": not any(out[align(q["end_offset"], q["page_size"]):]),
}
req(all(invariants.values()), str(invariants))
# Use the actual compiled kernel banner, not the repack timestamp.
banners = set(re.findall(rb"Linux version 5\.10[^\x00\n\r]{1,600}", native))
banners = {x.decode("ascii", errors="replace") for x in banners if re.search(rb"\b(?:Mon|Tue|Wed|Thu|Fri|Sat|Sun) (?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)\s+\d{1,2} \d\d:\d\d:\d\d ", x)}
req(len(banners) == 1, "ambiguous or absent compiled kernel build banner")
banner = next(iter(banners))
timestamp = re.search(r"\b(?:Mon|Tue|Wed|Thu|Fri|Sat|Sun) (?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)\s+\d{1,2} \d\d:\d\d:\d\d (?:[A-Z]+ )?\d{4}", banner)
req(timestamp is not None, "compiled build timestamp")
pkg = Path("package")
pkg.mkdir(exist_ok=True)
(pkg / "P491-PERF1.boot.img").write_bytes(out)
(pkg / ".config").write_bytes(new)
(pkg / "SPK5.config").write_bytes(old)
(pkg / "System.map").write_bytes(b["System.map"])
(pkg / "P491-PERF1-config.diff").write_text(diff)
(pkg / "P491-PERF1-cmdline.diff").write_text("")
(pkg / "kernel-build.txt").write_text(banner + "\n")
(pkg / "README-DO-NOT-FLASH.txt").write_text("P491 PERF1 review candidate. NO FLASH until Claude approves. ROM refpack audit remains incomplete. No hardware verification claimed.\n")
(pkg / "P491-PERF1-PACKAGE-REVIEW.md").write_bytes(Path("ci/P491-PERF1-PACKAGE-REVIEW.md").read_bytes())
report = dict(status="SPK5_EXACT_TEMPLATE_PERF1_REPACK_PASS", flash_authorized=False,
    hardware_validated=False, rom_refpack_audit_complete=False,
    template_commit=SPK, accepted_source_commit=BASE, packaging_commit=git("rev-parse","HEAD").decode().strip(),
    spk5_artifact_id=PINS["spk5"][0], perf1_artifact_id=PINS["perf1"][0],
    spk5_archive_sha256=PINS["spk5"][3], perf1_archive_sha256=PINS["perf1"][3],
    template_boot_sha256=sha(source), boot_sha256=sha(out), kernel_sha256=sha(native),
    ramdisk_sha256=sha(q["ramdisk"]), dtb_sha256=sha(q["dtb"]),
    config_sha256=sha(new), spk5_config_sha256=sha(old), config_added_lines=6, config_removed_lines=2,
    cmdline=q["cmdline"], command_line_capacity=4096, runtime_cmdline_length_unverified=True,
    kernel_banner=banner, kernel_build_time=timestamp.group(), invariants=invariants,
    changed_header_fields=["kernel_size", "boot_id"])
(pkg / "P491-PERF1-provenance.json").write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
print(json.dumps(report, indent=2, sort_keys=True))
