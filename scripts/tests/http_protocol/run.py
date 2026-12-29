# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the Windows LLCore integration test against a built RelWithDebInfo tree.
Requires Python 3, Node 20+, openssl 3 and a Visual Studio x64 developer prompt.
"""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import xml.etree.ElementTree as ET

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
BUILD = REPO / "build-vc180-64"
TEMP = REPO / ".fixture-tmp"


def compile_client(work):
    # Use this build's definitions, headers and libraries, including the selected curl.
    core = ET.parse(BUILD / "llcorehttp/llcorehttp.vcxproj")
    viewer = ET.parse(BUILD / "newview/vulkanstorm-bin.vcxproj")
    def options(project, tag):
        group = next(g for g in project.findall("{*}ItemDefinitionGroup")
                     if "RelWithDebInfo" in g.get("Condition", ""))
        return group.find(".//{*}" + tag).text.split(";")

    defines = ["/D" + d for d in options(core, "PreprocessorDefinitions")
               if not d.startswith(("%", "CMAKE_INTDIR"))]
    includes = ["/I" + i for i in options(core, "AdditionalIncludeDirectories") if not i.startswith("%")]
    includes += ["/I" + i for i in re.findall(r'/external:I\s+"([^"]+)"', options(core, "AdditionalOptions")[0])]
    includes.append("/I" + str(REPO / "indra/llcorehttp"))
    libraries = []
    for lib in options(viewer, "AdditionalDependencies"):
        if lib.startswith(".."):
            path = (BUILD / "newview" / lib).resolve()
            if path.stem not in ("llcorehttp", "llmessage", "llcommon", "llmath", "llfilesystem", "llxml") \
                    and "packages" not in path.parts:
                continue
            libraries.append(str(path))
        elif lib and not lib.startswith("%") and lib.lower() != "nvapi.lib":
            libraries.append(lib)
    args = ["/nologo", "/MD", "/std:c++20", "/EHsc", "/O2", "/arch:AVX2", *defines, *includes,
            str(HERE / "protocol.cpp"), "/Feprotocol.exe", "/link", "/LTCG", "/NODEFAULTLIB:LIBCMT",
            "/LIBPATH:" + str(BUILD / "packages/lib/release"), *libraries]
    (work / "client.rsp").write_text(subprocess.list2cmdline(args), encoding="utf-8")
    subprocess.run(["cl", "@client.rsp"], cwd=work, check=True)


def run(work):
    (work / "test.cnf").write_text("[req]\ndistinguished_name=dn\n[dn]\n", encoding="ascii")
    subprocess.run(["openssl", "req", "-config", "test.cnf", "-x509", "-newkey", "ec",
                    "-pkeyopt", "ec_paramgen_curve:prime256v1", "-noenc", "-days", "1",
                    "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
                    "-keyout", "key.pem", "-out", "cert.pem"], cwd=work, check=True)
    peer = subprocess.Popen(["node", str(HERE / "peer.mjs")], cwd=work, text=True,
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    try:
        ports = peer.stdout.readline().split()
        if len(ports) != 4 or not all(p.isdecimal() for p in ports):
            raise RuntimeError("local server failed to start")
        subprocess.run([str(work / "protocol.exe"), str(work / "cert.pem"), *ports],
                       cwd=work, timeout=60, check=True, env=dict(os.environ, NO_PROXY="*"))
    finally:
        peer.stdin.close()
        try:
            peer.wait(timeout=5)
        except subprocess.TimeoutExpired:
            peer.kill()
            peer.wait()
    if peer.returncode:
        raise RuntimeError("local HTTP peer failed")


if __name__ == "__main__":
    TEMP.mkdir(exist_ok=True)
    os.environ.update(TEMP=str(TEMP), TMP=str(TEMP))
    with tempfile.TemporaryDirectory(dir=TEMP) as folder:
        compile_client(Path(folder))
        run(Path(folder))
