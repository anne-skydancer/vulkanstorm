# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""The permanent parity check of the light and shadow code against Firestorm 7.2.5.

Vulkanstorm's light and shadow code is Firestorm 7.2.5's (tag Firestorm_Release_7.2.5.81788) plus
a short, written-down list of kept differences. This check keeps it so: it compares the guarded
files and functions with the tag and fails on any difference that is not in the list below.

What is guarded:
  FROZEN_DIRS    every shader of these directories that exists in the tag must equal the tag,
                 except the files named in MIXED_FILES (and EXEMPT_FILES, which are not light code)
  FROZEN_FILES   C++ files that must equal the tag
  MIXED_FILES    shaders that differ from the tag only by the allowed hunks listed for them
  FUNCTIONS      LLPipeline member functions that differ from the tag's only by the allowed hunks
  llvolume.cpp   the tag plus the five mesh security fixes (pending until PR #681 is in the history)

An allowed hunk is one block of changed lines of `git diff -U0` between the tag's text and ours
(line endings ignored): the removed lines and the added lines, written here as a SHA-256 of both
(label, removed-line count, added-line count, hash). `--show FILE_OR_FUNCTION` prints the hunks of
the current text with their hashes. A hunk of ours that is not in the list fails, and so does a
listed hunk that is no longer there (the list must stay exact). To add or retire an allowance,
change it here in a reviewed commit; no other edit of a guarded text gets through.

The tag is read from the checkout when it is there, else fetched alone and shallow
(`git fetch --depth=1`, one commit, no history) from the Firestorm repository.

Usage:  python3 scripts/light/check_upstream_parity.py [--show NAME]
Exit status 0 when everything agrees.
"""
import functools
import hashlib
import re
import subprocess
import sys
import tempfile
from pathlib import Path

TAG = "Firestorm_Release_7.2.5.81788"
TAG_URL = "https://github.com/FirestormViewer/phoenix-firestorm.git"
ROOT = Path(__file__).resolve().parents[2]

SHADERS = "indra/newview/app_settings/shaders/"
FROZEN_DIRS = [SHADERS + d for d in (
    "class1/deferred/", "class1/lighting/", "class1/windlight/", "class1/environment/", "class1/gltf/",
    "class2/deferred/", "class3/deferred/")]

# Tag shaders of those directories that are not light and shadow code, or are sky, cloud, night-sky and
# transparency code that was extended on purpose: they are not compared.
EXEMPT_FILES = {
    SHADERS + "class1/deferred/rlvF.glsl",
    SHADERS + "class1/deferred/cloudsF.glsl", SHADERS + "class1/deferred/cloudsV.glsl",
    SHADERS + "class1/deferred/moonF.glsl", SHADERS + "class1/deferred/skyF.glsl",
    SHADERS + "class1/deferred/skyV.glsl", SHADERS + "class1/deferred/starsF.glsl",
    SHADERS + "class1/deferred/sunDiscF.glsl", SHADERS + "class1/environment/srgbF.glsl",
}

FROZEN_FILES = [
    "indra/newview/lldrawpoolavatar.cpp",
    "indra/newview/lldrawable.cpp",
]

# file -> [(label, removed lines, added lines, sha256 of both)]; filled in below
MIXED_FILES = {}
# "LLPipeline::name" -> same list; filled in below
FUNCTIONS = {}

# llvolume.cpp: the tag plus the five security fixes of PR #681 (6c579945359, 28a63149c03, ef44abdcf3d,
# 87379e897f6, 026db023eeb). Until that PR's last commit is in the history the entry is not enforced
# (the file is still the older text); from then on it is, with no further edit here.
LLVOLUME = "indra/llmath/llvolume.cpp"
LLVOLUME_ENFORCED_FROM = "1c74534c88c"   # PR #681's tip when this was written
LLVOLUME_HUNKS = []

# --- data (generated with --show, reviewed) ---------------------------------------------------------
# D1 = the sun/moon handover lines in the sun shadow (primary light direction and strength);
# D3 = our fixes of upstream's shadow defects kept by the owner (sun PCF receiver-plane bias, projector fade
# by camera distance); D4 = shutdown releases; L2/L3/L7/AT2-2 = the kept cloud-shadow, handover, volumetric
# cloud and physical-sky stages; transparency = stochastic transparency's blocks.
MIXED_FILES.update({
    SHADERS + 'class1/deferred/shadowUtil.glsl': [
        ('D1', 2, 2, 'd0af527dce04df6df570'),
        ('D3', 0, 1, '542e8c0dcb399211b98d'),
        ('D1', 1, 0, '90b4bcf59d3bb7a04902'),
        ('D3', 1, 32, 'afc9642b722005ca5ffb'),
        ('D3', 0, 1, 'd80b110de82dcea54fab'),
        ('D3', 0, 1, '4fbc5101d663062a4dcf'),
        ('D3', 1, 5, '46d770e3ef74d1f5252d'),
        ('D3', 4, 5, '8fbe7ed2606f8621d8fb'),
        ('D1', 1, 1, '3c608f1a4d1b0b179fa0'),
        ('D1', 1, 1, '5b6902767d7489668f74'),
        ('D1', 1, 1, '98c384a8ab2409b7037c'),
        ('D1', 1, 1, '894e7c65522417db70c9'),
        ('D1', 1, 1, '21044b99f6b0bb71cd79'),
        ('D1', 1, 3, 'a5395ec16c3594b08fc9'),
        ('D3', 1, 0, '4f3f80ca28b0d98b9768'),
        ('D3', 12, 0, 'e6941c05fdea86bc7668'),
        ('D3', 13, 11, '2eba8adc14b5b8da8b07'),
        ('D3', 1, 6, '27c049c2a938b46cb044'),
        ('D3', 1, 2, 'ecd9349c052a6c62edbc'),
        ('D3', 1, 2, 'd36dec0e4635340ef987'),
        ('D3', 1, 0, 'e6030eb9cf805468ab17'),
    ],
    SHADERS + 'class3/deferred/softenLightF.glsl': [
        ('L3 handover', 3, 1, '09bc9fc97a9cf57e48f7'),
        ('transparency', 0, 128, '485c574ec970289360fe'),
        ('L3 handover', 1, 1, 'dddebe5508b20d512942'),
        ('AT2-2', 0, 9, '7057656df5fe53032e71'),
        ('AT2-2', 1, 1, '5fbfc52c5730d974ad38'),
        ('AT2-2', 1, 1, '1e0d7d503b4ebc8cfbab'),
        ('AT2-2', 2, 25, '0c87b2c13ab1d5240ecc'),
        ('AT2-2', 1, 11, 'd176a172bda8649cde02'),
    ],
    SHADERS + 'class2/deferred/alphaF.glsl': [
        ('transparency', 0, 5, 'e8c15155171640aaa59c'),
        ('L3 handover', 2, 1, '4659f0d24f4c2fd8fe65'),
        ('transparency', 4, 4, '8793a691f738300137bf'),
        ('transparency', 1, 1, '280c9d2e81ab57c8ca64'),
        ('L3 handover', 1, 0, '90b4bcf59d3bb7a04902'),
        ('transparency', 1, 1, '79ebc5ae6b12142d72e5'),
        ('L3 handover', 1, 1, '2a3d6a63ff8e3d03de01'),
        ('transparency', 0, 8, 'eaaa243daa70d2ab4051'),
        ('L3 handover', 1, 0, 'e6030eb9cf805468ab17'),
    ],
    SHADERS + 'class2/deferred/pbralphaF.glsl': [
        ('transparency', 0, 5, 'e8c15155171640aaa59c'),
        ('L3 handover', 3, 1, '243aacf1144f733b90b1'),
        ('transparency', 1, 1, 'c9e04ae1ec39e8a88e3d'),
        ('transparency', 1, 1, '64e6d1bd5de7d2a479b1'),
        ('transparency', 4, 4, '1baccba91098070847b1'),
        ('transparency', 1, 1, 'd06bad6ea25c995e6a14'),
        ('transparency', 2, 2, '002d30d05356e781e27e'),
        ('L3 handover', 1, 0, 'e6030eb9cf805468ab17'),
        ('L3 handover', 1, 1, 'dddebe5508b20d512942'),
        ('transparency', 0, 8, '4a7abffdffea677e5fae'),
        ('transparency', 1, 1, '64e6d1bd5de7d2a479b1'),
        ('transparency', 2, 2, 'ce2658046925e4d4c831'),
        ('transparency', 1, 1, 'd06bad6ea25c995e6a14'),
        ('L3 handover', 1, 0, 'e6030eb9cf805468ab17'),
        ('L3 handover', 1, 0, 'e6030eb9cf805468ab17'),
    ],
    SHADERS + 'class2/deferred/sunLightF.glsl': [
        ('L3 handover', 1, 1, 'f6b031363dad920be6e8'),
    ],
    SHADERS + 'class3/deferred/hazeF.glsl': [
        ('L3 handover', 3, 1, '09bc9fc97a9cf57e48f7'),
        ('L3 handover', 1, 1, 'dddebe5508b20d512942'),
    ],
    SHADERS + 'class3/deferred/materialF.glsl': [
        ('transparency', 0, 5, 'e8c15155171640aaa59c'),
        ('L3 handover', 1, 0, '90b4bcf59d3bb7a04902'),
        ('transparency', 1, 1, '64e6d1bd5de7d2a479b1'),
        ('L3 handover', 2, 1, '4659f0d24f4c2fd8fe65'),
        ('transparency', 1, 1, 'dab56d64c924107521db'),
        ('transparency', 2, 2, '002d30d05356e781e27e'),
        ('transparency', 1, 1, 'b0d24fb8ea6e7ec5318b'),
        ('transparency', 1, 1, 'b9b171b26885e536b0a7'),
        ('transparency', 2, 2, 'bc88e9ad79ef0b5dd292'),
        ('transparency', 0, 17, '8b335ca842d4b3dd2003'),
        ('transparency', 0, 41, 'c43ca05932195ddfc692'),
        ('L3 handover', 1, 1, '1ee4d1a9b1560321a438'),
        ('transparency', 0, 1, 'e87ef398d3183933c3de'),
        ('L3 handover', 1, 0, 'e6030eb9cf805468ab17'),
    ],
    SHADERS + 'class1/windlight/atmosphericsFuncs.glsl': [
        ('L3 handover', 1, 0, '8bee69534efdeaae3fc5'),
        ('transparency', 0, 7, '7d4c0a6b2368eb8ce74c'),
        ('L3 handover', 0, 49, '4529cf347bd73ba46628'),
        ('L3 handover', 7, 4, '4b19b6ae4811ecfefcc2'),
        ('L3 handover', 4, 0, '934508dde9af1268a6f2'),
        ('transparency', 1, 6, 'b9c3336db6ebba374a09'),
        ('transparency', 1, 2, '76372b185955b09435f7'),
        ('transparency', 1, 14, 'd3af64fa45d18c017cac'),
        ('AT2-2', 1, 1, 'abeffd78eee3efedb216'),
        ('AT2-2', 0, 7, '7be6d76307f0c489577f'),
    ],
    SHADERS + 'class1/windlight/atmosphericsV.glsl': [
        ('L3 handover', 3, 1, '581d35fcde02326dc853'),
        ('L3 handover', 1, 1, '1ee4d1a9b1560321a438'),
    ],
    SHADERS + 'class1/deferred/emissiveF.glsl': [
        ('transparency', 2, 2, 'bc88e9ad79ef0b5dd292'),
        ('transparency', 1, 3, '2972465b9fffeddeb723'),
    ],
    SHADERS + 'class1/deferred/fullbrightF.glsl': [
        ('transparency', 0, 5, 'e8c15155171640aaa59c'),
        ('transparency', 3, 3, '0bf35258fd0781527b42'),
        ('transparency', 0, 8, 'eaaa243daa70d2ab4051'),
    ],
    SHADERS + 'class1/deferred/pbrglowF.glsl': [
        ('transparency', 2, 2, '47c1e4cd38c4e4adcba4'),
        ('transparency', 2, 2, 'ce2658046925e4d4c831'),
        ('transparency', 1, 2, '576c011de419d50fd669'),
    ],
    SHADERS + 'class1/gltf/pbrmetallicroughnessF.glsl': [
        ('transparency', 0, 5, 'e8c15155171640aaa59c'),
        ('transparency', 0, 10, '2349df22b5e01ae2c261'),
        ('bounds fix', 1, 1, '0c2e1f86daa1e7829e67'),
        ('transparency', 4, 4, '6e6c328c9a1832186036'),
        ('transparency', 2, 2, '80e121b94e3609ac1b1e'),
        ('transparency', 3, 3, 'c9068bbcf3a37006751c'),
        ('transparency', 1, 1, '9e464595685da2d68b52'),
        ('AT2-2', 3, 3, '8630fca03f1bda9048c0'),
        ('transparency', 0, 14, 'c9d05e0b335df1e47b20'),
        ('L3 handover', 1, 1, '50369c5aa87d1c27673e'),
        ('AT2-2', 1, 8, '009a1c0a0f23a332d3b8'),
        ('AT2-2', 1, 8, 'c3dec8406bd437aeb117'),
    ],
    SHADERS + 'class1/gltf/pbrmetallicroughnessV.glsl': [
        ('bounds fix', 1, 1, '3f477cefc16c5ca3e2ad'),
        ('bounds fix', 4, 6, '0498f3ffd75faef32b72'),
        ('bounds fix', 1, 2, '19e8b9b28ec98c7e5405'),
    ],
})
FUNCTIONS.update({
    'LLPipeline::generateSunShadow': [
        ('L3 handover', 1, 5, '76f67423a3bc006447dc'),
        ('L3 handover', 1, 4, 'a37603dfe64991f7616e'),
    ],
    'LLPipeline::renderShadow': [
    ],
    'LLPipeline::setupSpotLight': [
    ],
    'LLPipeline::bindShadowMaps': [
    ],
    'LLPipeline::allocateShadowBuffer': [
    ],
    'LLPipeline::releaseShadowBuffers': [
        ('D4 shutdown', 0, 7, 'e26d9e2e0a3ea739f83b'),
    ],
    'LLPipeline::renderDeferredLighting': [
        ('L2 cloud shadows', 0, 7, 'b6f26a0b9897329ba313'),
        ('L3 handover', 0, 8, '3c129acb5374e936c743'),
        ('AT2-2', 0, 74, 'b74bb5862085cb38af14'),
        ('AT2-2', 0, 10, '79284bc11fb29e7d40f3'),
        ('L7 clouds', 0, 8, '79adc09e79fc937637ce'),
    ],
    'LLPipeline::bindDeferredShader': [
        ('L2 cloud shadows', 0, 1, '014ed7ed29621fc53250'),
        ('D3 bias and fade', 2, 9, '0b731e13e85fc6792e82'),
        ('D3 bias and fade', 0, 8, 'ae88d1f642bca6c7949f'),
        ('L3 handover', 0, 1, '3720a62ef185e787311f'),
        ('L3/AT sun colour', 4, 2, 'f5a57dd344f89439c781'),
        ('L3/AT sun colour', 4, 1, '74382150feb8bf4d3ebd'),
    ],
    'LLPipeline::renderAlphaObjects': [
    ],
})
LLVOLUME_HUNKS.extend([
    ('PR #681 mesh security fix', 1, 1, 'b1c73af40a3c9b7677e0'),
    ('PR #681 mesh security fix', 1, 1, 'ccaa8063c4317a66b922'),
    ('PR #681 mesh security fix', 1, 37, '54acc811ffae975293d2'),
    ('PR #681 mesh security fix', 0, 6, 'fa431bac5ad656419476'),
    ('PR #681 mesh security fix', 1, 1, 'b134c2888ff6b3e5b2dc'),
    ('PR #681 mesh security fix', 0, 4, '88811e77483db4dd73e4'),
])



def git(*args, cwd=ROOT, check=True, text=True):
    return subprocess.run(["git", *args], cwd=cwd, capture_output=True, text=text, check=check)


def ensure_tag():
    if git("rev-parse", "--verify", "-q", TAG + "^{commit}", check=False).returncode == 0:
        return
    print(f"fetching {TAG} (one commit, shallow) from {TAG_URL}")
    git("fetch", "--no-tags", "--depth=1", TAG_URL, f"+refs/tags/{TAG}:refs/tags/{TAG}")


@functools.lru_cache(maxsize=None)
def tag_text(path):
    r = git("show", f"{TAG}:{path}", check=False, text=False)
    if r.returncode != 0:
        return None
    return r.stdout.decode("utf-8", "replace").replace("\r\n", "\n")


def our_text(path, root=ROOT):
    p = Path(root) / path
    if not p.exists():
        return None
    return p.read_bytes().decode("utf-8", "replace").replace("\r\n", "\n")


def hunks(old, new):
    """The changed blocks of `git diff -U0` old -> new: [(removed lines, added lines)]."""
    with tempfile.TemporaryDirectory() as d:
        a, b = Path(d, "a"), Path(d, "b")
        a.write_bytes(old.encode("utf-8"))
        b.write_bytes(new.encode("utf-8"))
        out = git("diff", "--no-index", "--no-color", "-U0", "--diff-algorithm=myers", str(a), str(b),
                  check=False, text=False).stdout.decode("utf-8", "replace")
    result, cur = [], None
    for line in out.split("\n"):
        if line.startswith("@@"):
            cur = ([], [])
            result.append(cur)
        elif cur is not None and line.startswith("-"):
            cur[0].append(line[1:])
        elif cur is not None and line.startswith("+"):
            cur[1].append(line[1:])
    return [(tuple(r), tuple(a)) for r, a in result]


def digest(removed, added):
    h = hashlib.sha256()
    h.update(("-" + "\n-".join(removed) + "\n+" + "\n+".join(added)).encode("utf-8"))
    return h.hexdigest()[:20]


def compare(name, old, new, allowed):
    """Problems of `new` against the tag's `old` and the allowed hunks [(label, nr, na, digest)]."""
    if old is None:
        return [f"{name}: not in the tag"]
    if new is None:
        return [f"{name}: missing from the tree"]
    if old == new and not allowed:
        return []
    problems = []
    left = list(allowed)
    for removed, added in hunks(old, new):
        d = digest(removed, added)
        match = next((a for a in left if a[3] == d), None)
        if match:
            left.remove(match)
        else:
            first = (added or removed or ("",))[0].strip()[:70]
            problems.append(f"{name}: a change that is not allowed (-{len(removed)} +{len(added)} lines, "
                            f"hash {d}, starts '{first}')")
    for label, nr, na, d in left:
        problems.append(f"{name}: the allowed change '{label}' (hash {d}) is gone or edited")
    return problems


def extract_function(text, qualified):
    """The text of a member function definition, from its signature line to the closing brace at column 0."""
    m = re.search(r"^[A-Za-z_][^\n;]*\b" + re.escape(qualified) + r"\s*\([^\n]*\n(?:[^\n]*\n)*?\{\n", text, re.M)
    if not m:
        return None
    end = text.find("\n}\n", m.end())
    return None if end < 0 else text[m.start():end + 3]


def files_of_dir(directory):
    out = git("ls-tree", "-r", "--name-only", TAG, directory).stdout.split("\n")
    return [f for f in out if f.endswith(".glsl")]


def llvolume_enforced():
    return git("merge-base", "--is-ancestor", LLVOLUME_ENFORCED_FROM, "HEAD", check=False).returncode == 0


def check_all(root=ROOT):
    problems = []
    frozen = []
    for d in FROZEN_DIRS:
        frozen += [f for f in files_of_dir(d) if f not in MIXED_FILES and f not in EXEMPT_FILES]
    for f in frozen + FROZEN_FILES:
        problems += compare(f, tag_text(f), our_text(f, root), [])
    for f, allowed in MIXED_FILES.items():
        problems += compare(f, tag_text(f), our_text(f, root), allowed)
    pipeline = "indra/newview/pipeline.cpp"
    tag_pipeline, our_pipeline = tag_text(pipeline), our_text(pipeline, root)
    for name, allowed in FUNCTIONS.items():
        problems += compare(name, extract_function(tag_pipeline, name), extract_function(our_pipeline, name), allowed)
    if llvolume_enforced():
        problems += compare(LLVOLUME, tag_text(LLVOLUME), our_text(LLVOLUME, root), LLVOLUME_HUNKS)
    else:
        print(f"note: {LLVOLUME} is not enforced yet (PR #681's {LLVOLUME_ENFORCED_FROM} is not in the history)")
    return problems, len(frozen) + len(FROZEN_FILES), len(MIXED_FILES), len(FUNCTIONS)


def show(name):
    ensure_tag()
    if name.startswith("LLPipeline::"):
        old = extract_function(tag_text("indra/newview/pipeline.cpp"), name)
        new = extract_function(our_text("indra/newview/pipeline.cpp"), name)
    else:
        old, new = tag_text(name), our_text(name)
    for removed, added in hunks(old, new):
        print(f"{digest(removed, added)}  -{len(removed)} +{len(added)}  {(added or removed)[0].strip()[:90]}")


def main(argv):
    ensure_tag()
    if len(argv) == 3 and argv[1] == "--show":
        show(argv[2])
        return 0
    problems, frozen, mixed, functions = check_all()
    for p in problems:
        print("FAIL " + p)
    if problems:
        print(f"{len(problems)} difference(s) from Firestorm 7.2.5 that are not in the allowed list "
              f"(scripts/light/check_upstream_parity.py)")
        return 1
    print(f"ok: {frozen} files equal the tag, {mixed} mixed files and {functions} functions differ by their allowed hunks only")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
