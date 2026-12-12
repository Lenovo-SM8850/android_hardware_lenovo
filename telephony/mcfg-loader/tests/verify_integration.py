#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check MCFG AIDL, app, native service, SELinux, init and VINTF inputs.

Use read-only Android prebuilts and existing host artifacts. Write generated
files under --scratch. The platform policy input must exclude Lenovo rules:
the script adds the MCFG rules from this checkout before checking neverallows.
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET


def run(command, capture=False):
    command = list(map(str, command))
    print("COMMAND: " + " ".join(command), flush=True)
    return subprocess.run(command, check=True, cwd=out, env=environment,
                          stdout=subprocess.PIPE if capture else None).stdout


def mcfg_rows(path):
    return "".join(line + "\n" for line in path.read_text().splitlines()
                   if "mcfg" in line.lower() and not line.lstrip().startswith("#"))


def check_init():
    scripts = {
        "loader": ("boot", f"interface aidl {name}.IMcfgLoader/default"),
        "restart": ("property:vendor.lenovo.mcfg.restart=1", None),
    }
    for suffix, (trigger, interface) in scripts.items():
        service = "vendor.lenovo.mcfg-" + suffix
        rc = core / (service + ".rc")
        blocks = {}
        for line in rc.read_text().splitlines():
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            if not line[0].isspace():
                commands = blocks.setdefault(line, [])
            else:
                commands.append(line.strip())
        declaration = f"service {service} /vendor/bin/{service}"
        if declaration not in blocks or interface and interface not in blocks[declaration]:
            raise ValueError(f"{rc} is missing the {service} service declaration or its AIDL instance")
        if f"start {service}" not in blocks.get(f"on {trigger}", []):
            raise ValueError(f"{rc} does not start {service} on {trigger}")
        run([tools / "host_init_verifier", rc])


def check_vintf(version):
    manifest = core / "vendor.lenovo.mcfg-loader.xml"
    matrix = hardware / "vintf/device_framework_matrix.xml"
    for xml, expected in [(manifest, {"version": version, "fqname": "IMcfgLoader/default"}),
                          (matrix, {"version": version, "interface/name": "IMcfgLoader",
                                    "interface/instance": "default"})]:
        entries = [entry for entry in ET.parse(xml).getroot().findall("hal")
                   if entry.findtext("name") == name]
        if (len(entries) != 1 or entries[0].get("format") != "aidl"
                or any(entries[0].findtext(key) != value for key, value in expected.items())):
            raise ValueError(f"{xml} does not declare {name}.IMcfgLoader/default V{version}")
        run([tools / "assemble_vintf", "-i", xml, "-o", out / xml.name])


def check_policy():
    policy = hardware / "sepolicy/qti"
    shared = ["public/attributes", "public/service.te", "vendor/file.te", "vendor/property.te",
              "vendor/genfs_contexts"]
    qti = root / "device/qcom/sepolicy_vndr/sm8850"
    qti_declarations = []
    for subdir, type_name in [("generic", "vendor_sysfs_ssr"), ("generic", "firmware_file"),
                              ("qva", "vendor_sysfs_rproc_state")]:
        path = qti / subdir / "vendor/common/file.te"
        matches = [line for line in path.read_text().splitlines() if line.startswith(f"type {type_name},")]
        if len(matches) != 1:
            raise ValueError(f"{path} must declare {type_name} once")
        qti_declarations.extend(matches)
    local = out / "policy/mcfg.te"
    local.write_text("\n".join(qti_declarations) + "\n" +
                     "".join(mcfg_rows(policy / path) for path in shared))
    macros = root / "system/sepolicy/public"
    expanded = run([root / "prebuilts/build-tools/linux-x86/bin/m4", "-Dtarget_build_variant=user",
                    "-Dtarget_full_treble=true", "-Dtarget_compatible_property=true",
                    "-Dtarget_exclude_build_test=false", macros / "global_macros", macros / "neverallow_macros",
                    macros / "te_macros", local, policy / "public/hal_lenovo_mcfg.te",
                    policy / "private/lenovo_mcfg_coordinator.te", policy / "vendor/vendor_lenovo_mcfg_loader.te",
                    policy / "vendor/vendor_lenovo_mcfg_restart.te"], capture=True).decode()
    base = args.policy_conf.read_text()
    position = base.index("role r;")
    combined = out / "policy/combined.conf"
    combined.write_text(base[:position] + expanded + "\n" + base[position:])
    binary = out / "policy/policy"
    run([tools / "checkpolicy", "-M", "-c", "30", "-o", binary, combined])
    for option, context in [(None, "file_contexts"), ("-s", "service_contexts"), ("-p", "property_contexts"),
                            (None, "seapp_contexts")]:
        source = policy / ("private" if context == "seapp_contexts" else "vendor") / context
        rows = mcfg_rows(source)
        if not rows:
            raise ValueError(f"No MCFG entries in {source}")
        if context == "file_contexts" and args.device:
            rows += mcfg_rows(args.device / "sepolicy/vendor/file_contexts")
        contexts = out / "policy" / context
        contexts.write_text(rows)
        if context == "seapp_contexts":
            run([tools / "checkseapp", "-p", binary, "-o", out / "policy/seapp_contexts.checked", contexts])
        else:
            run([tools / "checkfc", *([option] if option else []), binary, contexts])


def check_app():
    compiled = out / "res/resources.zip"
    run([tools / "aapt2", "compile", "--dir", app / "res", "-o", compiled])
    print("PASS: MCFG app resource compilation", flush=True)
    if not args.app_overlays or not args.app_classpath:
        print("SKIP: resource link and Java compile require --app-overlays and --app-classpath")
        return False
    overlays = [Path(line) for line in args.app_overlays.read_text().splitlines() if line]
    resources = (args.platform_resources or root / "prebuilts/sdk/current/public/android.jar").resolve()
    run([tools / "aapt2", "link", "--manifest", app / "AndroidManifest.xml", "-I", resources,
         "--auto-add-overlay", "--no-static-lib-packages", "--java", out / "gen",
         "--min-sdk-version", "37", "--target-sdk-version", "37", "-o", out / "res/resources.apk",
         *[arg for overlay in [*overlays, compiled] for arg in ("-R", overlay)]])
    classpath = os.pathsep.join([str(args.platform_header_jar.resolve()), args.app_classpath])
    system = ["--system", args.java_system.resolve()] if args.java_system else []
    run(["javac", *system, "-encoding", "UTF-8", "-Xlint:all", "-classpath", classpath, "-d", out / "classes",
         *sorted((out / "java").rglob("*.java")), *sorted((out / "gen").rglob("*.java")),
         *sorted((app / "src").rglob("*.java"))])
    return True


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--android-source", type=Path, required=True)
parser.add_argument("--device", type=Path, help="also check the device's MCFG file labels")
parser.add_argument("--scratch", type=Path, required=True)
parser.add_argument("--platform-header-jar", type=Path, required=True)
parser.add_argument("--tools-dir", type=Path, required=True)
parser.add_argument("--policy-conf", type=Path, required=True)
parser.add_argument("--platform-resources", type=Path, help="platform resource APK for aapt2")
parser.add_argument("--app-overlays", type=Path, help="list of compiled dependency resources, one absolute path per line")
parser.add_argument("--app-classpath", help="absolute Java dependency paths separated by the OS classpath separator")
parser.add_argument("--java-system", type=Path, help="Android Java system modules directory")
args = parser.parse_args()
root = args.android_source.resolve()
scratch = args.scratch.resolve()
tools = args.tools_dir.resolve()
core = Path(__file__).resolve().parent.parent
hardware = core.parents[1]
app = hardware / "packages/McfgLoader"
aidl = hardware / "interfaces/mcfg"
name = "vendor.lenovo.hardware.mcfg"
if scratch.is_relative_to(root) or scratch.is_relative_to(hardware):
    parser.error("--scratch must be outside both source trees")
scratch.mkdir(parents=True, exist_ok=True)
out = Path(tempfile.mkdtemp(prefix="mcfg-integration-", dir=scratch))
for directory in ["ndk", "include", "java", "classes", "api", "res", "gen", "policy"]:
    (out / directory).mkdir()
environment = os.environ.copy()
environment["LD_LIBRARY_PATH"] = str(tools.parent / "lib64")

compiler = root / "prebuilts/build-tools/linux-x86/bin/aidl"
files = sorted((aidl / "vendor/lenovo/hardware/mcfg").glob("*.aidl"))
run([compiler, "--dumpapi", "--structured", "--stability=vintf", "-I" + str(aidl), "--out=" + str(out / "api"), *files])
api = aidl.parent / "aidl_api" / name
version = "1"
if {p.name for p in api.iterdir() if p.is_dir() and p.name.isdigit()} != {version}:
    raise ValueError("unpublished MCFG HAL must have only frozen version 1")
for checked_in in [api / version, api / "current"]:
    run([compiler, "--stability=vintf", "--checkapi=equal", checked_in, out / "api"])
hash_input = "".join(hashlib.sha1(p.read_bytes()).hexdigest() + "  ./" + p.relative_to(api / version).as_posix() + "\n"
                     for p in sorted((api / version).rglob("*.aidl"))) + "latest-version\n"
digest = hashlib.sha1(hash_input.encode()).hexdigest()
if digest != (api / version / ".hash").read_text().strip():
    raise ValueError("frozen AIDL hash mismatch")
for language in ["java", "ndk"]:
    command = [compiler, "--lang=" + language, "--structured", "--stability=vintf", "--version=" + version,
               "--hash=" + digest, "-I" + str(aidl), "--out=" + str(out / language)]
    if language == "ndk":
        command.append("--header_out=" + str(out / "include"))
    run(command + files)
clang = root / "prebuilts/clang/host/linux-x86/clang-r584948b/bin/clang++"
includes = [out / "include", root / "frameworks/native/libs/binder/ndk/include_ndk",
            root / "frameworks/native/libs/binder/ndk/include_cpp", root / "frameworks/native/libs/binder/ndk/include_platform",
            root / "system/libbase/include", root / "external/jsoncpp/include", root / "external/selinux/libselinux/include"]
run([clang, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-D__INTRODUCED_IN(x)=", "-Wno-nullability-completeness",
     *["-I" + str(p) for p in includes], "-c", core / "service.cpp", "-o", out / "service.o"])
check_init()
check_vintf(version)
check_policy()
print("PASS: frozen AIDL, native object, strict policy/context checks, init rc, VINTF XML", flush=True)
if not check_app():
    raise SystemExit(1)
print("PASS: MCFG app resource link and Java compile")
print("NOT VERIFIED: Android target link/Soong, debug router policy, Treble policy split, runtime/device transport and modem behavior")
