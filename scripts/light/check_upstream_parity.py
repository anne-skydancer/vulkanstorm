# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""The permanent parity check of the light and shadow code against Firestorm 7.2.5.

Vulkanstorm's light and shadow code is Firestorm 7.2.5's (tag Firestorm_Release_7.2.5.81788) plus
a short, written-down list of kept differences. This check keeps it so: it compares the guarded
files and functions with the tag and fails on any difference that is not in the list below.

What is guarded:
  FROZEN_DIRS    every shader of these directories that exists in the tag must equal the tag,
                 except the files named in MIXED_FILES (and EXEMPT_FILES, which are not light code);
                 no new shader with "shadow" in its name may appear there (NEW_SHADOW_SHADERS lists
                 the kept ones)
  FROZEN_FILES   C++ files that must equal the tag
  MIXED_FILES    shaders that differ from the tag only by the allowed hunks listed for them
  FUNCTIONS      member functions of LLPipeline (pipeline.cpp) and of the shader manager
                 (llviewershadermgr.cpp), every overload, that differ from the tag's only by the
                 allowed hunks

An allowed hunk is one block of changed lines of `git diff -U0` between the tag's text and ours
(line endings ignored): the removed lines, the added lines and the one line that follows the block,
written here as a SHA-256 of all three (label, removed-line count, added-line count, hash). The
following line pins the hunk to its place: a kept hunk cannot move or match elsewhere. `--show
FILE_OR_FUNCTION` prints the hunks of the current text with their hashes. A hunk of ours that is not
in the list fails, and so does a listed hunk that is no longer there (the list must stay exact). To
add or retire an allowance, change it here in a reviewed commit; no other edit of a guarded text
gets through. The check also fails when it compared too little (fewer frozen files than FROZEN_FLOOR,
or other counts than the lists below hold), so a git or list failure cannot pass silently.

The tag is read from the checkout when it is there. Otherwise one commit of it is fetched
(`git fetch --depth=1`) into a throwaway bare repository in a temporary directory, with a timeout
and three tries, and read from there: the checkout's refs, objects and shallow file are never touched.

Usage:  python3 scripts/light/check_upstream_parity.py [--show NAME]
Exit status 0 when everything agrees.
"""
import atexit
import functools
import hashlib
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

TAG = "Firestorm_Release_7.2.5.81788"
TAG_URL = "https://github.com/FirestormViewer/phoenix-firestorm.git"
ROOT = Path(__file__).resolve().parents[2]
FETCH_TRIES = 3
FETCH_TIMEOUT = 300   # seconds per try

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

# Shaders with "shadow" in their name that are not in the tag and are kept on purpose (L2 cloud shadows).
NEW_SHADOW_SHADERS = {
    SHADERS + "class1/deferred/cloudShadowMapF.glsl",
    SHADERS + "class1/deferred/cloudShadowVolF.glsl",
}

FROZEN_FILES = [
    "indra/newview/lldrawpoolavatar.cpp",
    "indra/newview/lldrawable.cpp",
]

# Where the functions are: "Class::" prefix -> file.
FUNCTION_FILES = {
    "LLPipeline::": "indra/newview/pipeline.cpp",
    "LLViewerShaderMgr::": "indra/newview/llviewershadermgr.cpp",
}

# What a complete check must have compared; fewer means the check lost something.
FROZEN_FLOOR = 100
EXPECTED_MIXED_FILES = 14
EXPECTED_FUNCTIONS = 24

# file -> [(label, removed lines, added lines, sha256 of removed, added and the following line)]; filled in below
MIXED_FILES = {}
# "Class::name" -> same list; filled in below
FUNCTIONS = {}

# --- data (generated with --show, reviewed) ---------------------------------------------------------
# D1 = the sun/moon handover lines in the sun shadow (primary light direction and strength);
# D3 = our fixes of upstream's shadow defects kept by the owner (sun PCF receiver-plane bias, projector fade
# by camera distance); D4 = shutdown releases; L2/L3/L7/AT2-2 = the kept cloud-shadow, handover, volumetric
# cloud and physical-sky stages; transparency = stochastic transparency's blocks; blank line = a deleted
# blank line next to such an edit.
MIXED_FILES.update({
    SHADERS + 'class1/deferred/shadowUtil.glsl': [
        ('D1', 2, 2, '7fd64512eaa7a913ae78'),
        ('D3', 0, 1, '7e19888f69dca30a4da9'),
        ('D1', 1, 0, '50540b054ed3035304d4'),
        ('D3', 1, 32, 'c3de0fb68f677e820dd5'),
        ('D3', 0, 1, 'c4553f4ceabfa66b2083'),
        ('D3', 0, 1, '4c8c847b3999072df4ad'),
        ('D3', 1, 5, '4ff191f420992b392d64'),
        ('D3', 4, 5, 'c73d4196ec98b8208ad1'),
        ('D1', 1, 1, 'db2747175f1cc15775ea'),
        ('D3', 1, 1, '01985b4708f4ddcff0e0'),
        ('D3', 1, 1, '96fb832a49bd5649fd17'),
        ('D3', 1, 1, 'e82a43252e9932a26b65'),
        ('D3', 1, 1, '130cdf483f3762068ed4'),
        ('D1', 1, 3, 'f40983ea6cf36e641654'),
        ('D3', 1, 0, '9cb771e61e29ca6b4235'),
        ('D3', 12, 0, 'dba744d003701eabbb81'),
        ('D3', 13, 11, '9b929173b3d1bc7b28d8'),
        ('D3', 1, 6, '1a6849b80136ca96e322'),
        ('D3', 1, 2, 'eb10d20bb08437929c8d'),
        ('D3', 1, 2, '1bcb42725948e7a7f028'),
        ('D3', 1, 0, '0c2b4d93b37c7a91710b'),
    ],
    SHADERS + 'class3/deferred/softenLightF.glsl': [
        ('L3 handover', 3, 1, '451232b4a783f2c38935'),
        ('AT2-2', 0, 128, '5209f9a07c93213245e0'),
        ('L3 handover', 1, 1, 'fc9428a366cfe2035f5c'),
        ('AT2-2', 0, 9, '069eff394f234bff72ba'),
        ('AT2-2', 1, 1, '4a346cfc62b078987766'),
        ('AT2-2', 1, 1, 'e5e7ad150847f4ce28e6'),
        ('AT2-2', 2, 25, '502ca8e8f4ecea6b5dad'),
        ('AT2-2', 1, 11, 'ed18773f5faca2bb0df0'),
    ],
    SHADERS + 'class2/deferred/alphaF.glsl': [
        ('transparency', 0, 5, 'e1506873dce96218147d'),
        ('L3 handover', 2, 1, '4b55555f44e0a59bb0ba'),
        ('transparency', 4, 4, '890726fa57bf65cb8917'),
        ('transparency', 1, 1, '9e880a131e17aa2fb461'),
        ('L3 handover', 1, 0, '87ae1b7dc57f00fe0a89'),
        ('transparency', 1, 1, 'b7c05d01e18dd166b089'),
        ('L3 handover', 1, 1, '87d4480ee1cddb379f4e'),
        ('transparency', 0, 8, '04c243b2ca915ef266a6'),
        ('blank line', 1, 0, '781525ce99466f493f87'),
    ],
    SHADERS + 'class2/deferred/pbralphaF.glsl': [
        ('transparency', 0, 5, 'c9b8727f08de4ff9bf5d'),
        ('L3 handover', 3, 1, 'd4693cfa4747039c69bd'),
        ('transparency', 1, 1, 'a785ae8a02cc50895cfb'),
        ('transparency', 1, 1, 'd24882219affe5916972'),
        ('transparency', 4, 4, 'f37d59820542bd4c960b'),
        ('transparency', 1, 1, '53b434f98c36373d0879'),
        ('transparency', 2, 2, '7413df63efdfd26ecd7f'),
        ('blank line', 1, 0, 'e2bb5cc8798a42194b16'),
        ('L3 handover', 1, 1, 'e19cfd3215b8379f2c83'),
        ('transparency', 0, 8, '939da32776ed17c53bd4'),
        ('transparency', 1, 1, 'd24882219affe5916972'),
        ('transparency', 2, 2, '47cf4839c8a6b4fb547b'),
        ('transparency', 1, 1, '53b434f98c36373d0879'),
        ('blank line', 1, 0, 'd5d4e0c079dca883f0ef'),
        ('blank line', 1, 0, '9bc36339e01f50d75903'),
    ],
    SHADERS + 'class2/deferred/sunLightF.glsl': [
        ('L3 handover', 1, 1, '6679c1f25a0018c1e6d8'),
    ],
    SHADERS + 'class3/deferred/hazeF.glsl': [
        ('L3 handover', 3, 1, '843b1570cb0e65951cae'),
        ('L3 handover', 1, 1, 'fc9428a366cfe2035f5c'),
    ],
    SHADERS + 'class3/deferred/materialF.glsl': [
        ('transparency', 0, 5, '04b27f3a277c1e3cb15f'),
        ('L3 handover', 1, 0, '74c66004f6990a3950e6'),
        ('transparency', 1, 1, 'd24882219affe5916972'),
        ('L3 handover', 2, 1, '4c5354c9d955f9d06897'),
        ('transparency', 1, 1, '22daeaff8a4d531e9591'),
        ('transparency', 2, 2, '7413df63efdfd26ecd7f'),
        ('transparency', 1, 1, '176f0aa16165a349c56d'),
        ('transparency', 1, 1, '2fbd436d0eef49b78ffc'),
        ('transparency', 2, 2, '38339771f0e182632cf5'),
        ('transparency', 0, 17, 'b663eec2813de5c21956'),
        ('transparency', 0, 41, '09e0bc7631124dd0ae9b'),
        ('L3 handover', 1, 1, '8acd34ddbce51a192c79'),
        ('transparency', 0, 1, '78628af8bed8fead459e'),
        ('blank line', 1, 0, '0c2b4d93b37c7a91710b'),
    ],
    SHADERS + 'class1/windlight/atmosphericsFuncs.glsl': [
        ('L3 handover', 1, 0, 'af7b41677d56e2b679a6'),
        ('transparency', 0, 7, '10a2ab9093ae6750afec'),
        ('L3 handover', 0, 49, '37e8612e54af68b819af'),
        ('L3 handover', 7, 4, 'bf1d0109b926248dcc5e'),
        ('L3 handover', 4, 0, '3bfbc996e19342747622'),
        ('transparency', 1, 6, '936e356a7a7171dd43e4'),
        ('transparency', 1, 2, 'b55f918efb01da71f605'),
        ('transparency', 1, 14, '8820a697b545ab318ca0'),
        ('AT2-2', 1, 1, 'e60ad85f929667845b8e'),
        ('AT2-2', 0, 7, '259524c398ffae63fbaf'),
    ],
    SHADERS + 'class1/windlight/atmosphericsV.glsl': [
        ('L3 handover', 3, 1, '2867bdf57c85b066167c'),
        ('L3 handover', 1, 1, '1d5e800677e0c9646611'),
    ],
    SHADERS + 'class1/deferred/emissiveF.glsl': [
        ('transparency', 2, 2, '38339771f0e182632cf5'),
        ('transparency', 1, 3, 'f4d4ff23f1ef01ee8f28'),
    ],
    SHADERS + 'class1/deferred/fullbrightF.glsl': [
        ('transparency', 0, 5, '62eb0d29df41200b1941'),
        ('transparency', 3, 3, '6d1940e08c70519d5766'),
        ('transparency', 0, 8, '39b588775d3eae1bb4ba'),
    ],
    SHADERS + 'class1/deferred/pbrglowF.glsl': [
        ('transparency', 2, 2, '3f267d94be4659e7d8b6'),
        ('transparency', 2, 2, '47cf4839c8a6b4fb547b'),
        ('transparency', 1, 2, '2874aecc39fd52edde0c'),
    ],
    SHADERS + 'class1/gltf/pbrmetallicroughnessF.glsl': [
        ('transparency', 0, 5, '1e77e2682fc37e7250ca'),
        ('transparency', 0, 10, 'fdf2b7cc9146f4f89d0a'),
        ('bounds fix', 1, 1, '1912db0aef05086f1103'),
        ('transparency', 4, 4, 'a7da54935e4e6e447e5d'),
        ('transparency', 2, 2, 'a39bc866ab64e26ef5e8'),
        ('transparency', 3, 3, 'c3184597222aa867dbc7'),
        ('transparency', 1, 1, '2dae0a99befbd2bb7334'),
        ('AT2-2', 3, 3, '8c81374ef27096c9879a'),
        ('transparency', 0, 14, 'ec91968488347195f489'),
        ('L3 handover', 1, 1, '932c2898aaa17b359205'),
        ('AT2-2', 1, 8, '47d15949f6c02f581ee2'),
        ('AT2-2', 1, 8, 'df4987db0ca268bdc1cd'),
    ],
    SHADERS + 'class1/gltf/pbrmetallicroughnessV.glsl': [
        ('bounds fix', 1, 1, '6f26959d3fc7122d7e78'),
        ('bounds fix', 4, 6, 'ba0ce2d199a3c3933b66'),
        ('bounds fix', 1, 2, '60ece2ba46c5189e8618'),
    ],
})
FUNCTIONS.update({
    'LLPipeline::generateSunShadow': [
        ('L3 handover', 1, 5, '92f87188e5dc256e26b7'),
        ('L3 handover', 1, 4, 'd75320d7a6ca424bfa36'),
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
        ('D4 shutdown', 0, 7, 'a029a1086f73d39a50db'),
    ],
    'LLPipeline::renderDeferredLighting': [
        ('L2 cloud shadows', 0, 7, '5e629c1b6050b570a5e1'),
        ('L3 handover', 0, 8, '8247384b6e8eb00bd89d'),
        ('AT2-2', 0, 74, '861f81b65ef1c7e503bd'),
        ('AT2-2', 0, 10, '250f1959ae1f6e8a0e75'),
        ('L7 clouds', 0, 8, 'a474ab154ec9d87f102c'),
    ],
    'LLPipeline::bindDeferredShader': [
        ('L2 cloud shadows', 0, 1, '1e18a3cf94116c196593'),
        ('D3 bias and fade', 2, 9, 'e2017f7ca4c83e8e16ba'),
        ('D3 bias and fade', 0, 8, '6dca6b9b7782688654a0'),
        ('L3 handover', 0, 1, 'fdf8315df560ed0a338d'),
        ('L3/AT sun colour', 4, 2, 'de94d598caa437e44e88'),
        ('L3/AT sun colour', 4, 1, '47ee0b180c1dad8a661e'),
    ],
    'LLPipeline::renderAlphaObjects': [
    ],
    'LLPipeline::unlinkDrawable': [
    ],
    'LLPipeline::updateCull': [
    ],
    'LLPipeline::updateGeom': [
    ],
    'LLPipeline::markVisible': [
    ],
    'LLPipeline::markMoved': [
    ],
    'LLPipeline::markTextured': [
    ],
    'LLPipeline::markRebuild': [
    ],
    'LLPipeline::stateSort': [
    ],
    'LLPipeline::shiftObjects': [
        ('transparency', 0, 4, '477a01579993e9a7a8ff'),  # '// The saved stochastic-transparency view is in th'
    ],
    'LLPipeline::releaseScreenBuffers': [
        ('transparency', 0, 2, '1610a155627dc400f429'),  # 'releaseAlphaStochastic(); // <Vulkanstorm/> stocha'
    ],
    'LLPipeline::refreshCachedSettings': [
    ],
    'LLPipeline::cleanup': [
        ('D4 shutdown', 0, 5, 'a69ed25199cc73701e56'),  # '// <Vulkanstorm/> sun and spot shadow targets are '
    ],
    'LLViewerShaderMgr::loadShadersDeferred': [
        ('upstream leak fix: GLTF blend shadow programs unloaded before reload (missing in 7.2.5)', 0, 2, '7c73c70f27ac24ec25da'),  # 'gDeferredShadowGLTFAlphaBlendProgram.unload();'
        ('L2/L7 clouds', 0, 19, 'db07b7f6b6f008adecc3'),  # 'gCloudShadowMapProgram.unload(); // <Vulkanstorm/>'
        ('transparency', 0, 1, 'c4cf9f9ff8591be6d02d'),  # 'unload_stochastic_shaders(); // <Vulkanstorm/>'
        ('transparency', 0, 7, '9a2a07d99aa2e0bcfd85'),  # ''
        ('transparency', 0, 6, '7f5849a652dc9529b47c'),  # '// <Vulkanstorm/> stochastic transparency: the var'
        ('transparency', 0, 8, '729ecd33f27b16c9c7a2'),  # "// <Vulkanstorm> stochastic transparency's alpha-o"
        ('transparency', 0, 2, '29589e0d2fcc661d6595'),  # 'sync_stochastic_variant(*shader); // <Vulkanstorm/'
        ('transparency', 0, 7, 'c9d032137e7583e3de0f'),  # "// <Vulkanstorm> stochastic transparency's alpha-o"
        ('transparency', 0, 1, '6568e7eff2f5675c65c5'),  # 'sync_stochastic_variant(*shader); // <Vulkanstorm/'
        ('transparency', 0, 8, '144508e244a2cec80a43'),  # ''
        ('AT2-2', 0, 3, '32608d501d4486080fe8'),  # '// <Vulkanstorm> stage AT2-2: real night sky evalu'
        ('L2/L7 clouds', 0, 127, 'fc7d6a0b0336912d8af1'),  # 'if (success)'
        ('transparency', 0, 80, '168b24edc701aa849384'),  # ''
    ],
    'LLViewerShaderMgr::setShaders': [
        ('shader cache', 0, 1, '85d5e627207ac75aae07'),  # 'hash_obj.update(shader_source_digest().asString())'
        ('shader cache', 2, 1, 'c6bd2c6d85bc5429d978'),  # 'deleteShaderObjects(); // <Vulkanstorm/> delete wh'
    ],
    'LLViewerShaderMgr::loadBasicShaders': [
        ('blank line', 1, 0, '036f29a88f9c78528a2d'),  # ''
        ('transparency', 0, 22, '296a04309b799d647bf4'),  # "// <Vulkanstorm> the stochastic engine's sampling "
    ],
})


def git(*args, cwd=None, check=True, text=True, git_dir=None, timeout=None):
    cmd = ["git"] + (["--git-dir", str(git_dir)] if git_dir else []) + list(args)
    return subprocess.run(cmd, cwd=None if git_dir else (cwd or ROOT), capture_output=True, text=text,
                          check=check, timeout=timeout)


_tag_git_dir = None   # None: the tag is read from the checkout; else the throwaway bare repository
_tag_tmp = None


def _drop_tag_tmp():
    global _tag_tmp
    if _tag_tmp is not None:
        _tag_tmp.cleanup()
        _tag_tmp = None


def ensure_tag():
    """Make the tag readable. In the checkout when it is there; else one commit of it, fetched into a
    throwaway bare repository, so the checkout's refs and shallow file are never touched."""
    global _tag_git_dir, _tag_tmp
    if git("rev-parse", "--verify", "-q", TAG + "^{commit}", check=False).returncode == 0:
        _tag_git_dir = None
        return
    if _tag_git_dir is not None:
        return
    _tag_tmp = tempfile.TemporaryDirectory(prefix="parity-tag-", ignore_cleanup_errors=True)
    atexit.register(_drop_tag_tmp)
    bare = Path(_tag_tmp.name)
    git("init", "-q", "--bare", str(bare), git_dir=None)
    error = ""
    for attempt in range(1, FETCH_TRIES + 1):
        print(f"fetching {TAG} (one commit) from {TAG_URL} into a temporary repository (try {attempt})")
        try:
            r = git("fetch", "--no-tags", "--depth=1", TAG_URL, f"+refs/tags/{TAG}:refs/tags/{TAG}",
                    git_dir=bare, check=False, timeout=FETCH_TIMEOUT)
            if r.returncode == 0:
                _tag_git_dir = bare
                return
            error = r.stderr.strip()
        except subprocess.TimeoutExpired:
            error = f"timed out after {FETCH_TIMEOUT} s"
        if attempt < FETCH_TRIES:
            time.sleep(3 * attempt)
    _drop_tag_tmp()
    raise SystemExit(f"cannot fetch {TAG} from {TAG_URL} in {FETCH_TRIES} tries: {error}")


def reset_tag_source():
    """For tests: forget the tag source and the text cache."""
    global _tag_git_dir
    _drop_tag_tmp()
    _tag_git_dir = None
    tag_text.cache_clear()


@functools.lru_cache(maxsize=None)
def tag_text(path):
    r = git("show", f"{TAG}:{path}", check=False, text=False, git_dir=_tag_git_dir)
    if r.returncode != 0:
        return None
    return r.stdout.decode("utf-8", "replace").replace("\r\n", "\n")


def our_text(path, root=None):
    p = Path(root or ROOT) / path
    if not p.exists():
        return None
    return p.read_bytes().decode("utf-8", "replace").replace("\r\n", "\n")


def hunks(old, new):
    """The changed blocks of `git diff -U0` old -> new: [(removed lines, added lines, the line of `new` after the block)]."""
    with tempfile.TemporaryDirectory() as d:
        a, b = Path(d, "a"), Path(d, "b")
        a.write_bytes(old.encode("utf-8"))
        b.write_bytes(new.encode("utf-8"))
        r = git("diff", "--no-index", "--no-color", "--text", "-U0", "--diff-algorithm=myers", str(a), str(b),
                check=False, text=False)
    if r.returncode not in (0, 1):
        raise RuntimeError(f"git diff failed ({r.returncode}): {r.stderr.decode('utf-8', 'replace').strip()}")
    lines = new.split("\n")
    result, cur = [], None
    for line in r.stdout.decode("utf-8", "replace").split("\n"):
        if line.startswith("@@"):
            m = re.match(r"@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@", line)
            start, count = int(m.group(1)), int(m.group(2)) if m.group(2) is not None else 1
            nxt = start if count == 0 else start - 1 + count   # 0-based index of the line after the block
            cur = ([], [], lines[nxt] if nxt < len(lines) else "")
            result.append(cur)
        elif cur is not None and line.startswith("-"):
            cur[0].append(line[1:])
        elif cur is not None and line.startswith("+"):
            cur[1].append(line[1:])
    return [(tuple(r), tuple(a), c) for r, a, c in result]


def digest(removed, added, following):
    h = hashlib.sha256()
    h.update(("-" + "\n-".join(removed) + "\n+" + "\n+".join(added) + "\n@" + following).encode("utf-8"))
    return h.hexdigest()[:20]


def compare(name, old, new, allowed):
    """Problems of `new` against the tag's `old` and the allowed hunks [(label, nr, na, digest)]."""
    if old is None:
        return [f"{name}: not in the tag"]
    if new is None:
        return [f"{name}: missing from the tree"]
    if old == new and not allowed:
        return []
    found = hunks(old, new)
    if old != new and not found:
        return [f"{name}: differs from the tag but the diff found no change (binary or unreadable text?)"]
    problems = []
    left = list(allowed)
    for removed, added, following in found:
        d = digest(removed, added, following)
        match = next((a for a in left if a[3] == d), None)
        if match:
            left.remove(match)
        else:
            first = (added or removed or ("",))[0].strip()[:70]
            problems.append(f"{name}: a change that is not allowed (-{len(removed)} +{len(added)} lines, "
                            f"hash {d}, starts '{first}')")
    for label, nr, na, d in left:
        problems.append(f"{name}: the allowed change '{label}' (hash {d}) is gone, edited or moved")
    return problems


def function_file(qualified):
    for prefix, path in FUNCTION_FILES.items():
        if qualified.startswith(prefix):
            return path
    raise KeyError(qualified)


def extract_function(text, qualified):
    """The text of every definition (overloads) of a member function, each from its signature line to the
    closing brace at column 0, joined; None when there is none."""
    parts = []
    for m in re.finditer(r"^[A-Za-z_][^\n;]*\b" + re.escape(qualified) + r"\s*\([^\n]*\n(?:[^\n]*\n)*?\{\n", text, re.M):
        end = text.find("\n}\n", m.end())
        if end < 0:
            return None
        parts.append(text[m.start():end + 3])
    return "\n".join(parts) if parts else None


def files_of_dir(directory):
    r = git("ls-tree", "-r", "--name-only", TAG, directory, git_dir=_tag_git_dir)
    return [f for f in r.stdout.split("\n") if f.endswith(".glsl")]


def new_shadow_shaders(root):
    """Shaders with "shadow" in the name in the frozen directories of the tree that are not in the tag."""
    found = []
    for d in FROZEN_DIRS:
        in_tag = set(files_of_dir(d))
        folder = Path(root or ROOT) / d
        if folder.is_dir():
            for p in sorted(folder.glob("*.glsl")):
                rel = d + p.name
                if "shadow" in p.name.lower() and rel not in in_tag and rel not in NEW_SHADOW_SHADERS:
                    found.append(rel)
    return found


def check_all(root=None):
    problems = []
    frozen = []
    for d in FROZEN_DIRS:
        frozen += [f for f in files_of_dir(d) if f not in MIXED_FILES and f not in EXEMPT_FILES]
    for f in frozen + FROZEN_FILES:
        problems += compare(f, tag_text(f), our_text(f, root), [])
    for f, allowed in MIXED_FILES.items():
        problems += compare(f, tag_text(f), our_text(f, root), allowed)
    texts = {}
    for name, allowed in FUNCTIONS.items():
        path = function_file(name)
        if path not in texts:
            texts[path] = (tag_text(path), our_text(path, root))
        old, new = texts[path]
        if old is None or new is None:
            problems.append(f"{path}: missing in the tag or in the tree")
            continue
        problems += compare(name, extract_function(old, name), extract_function(new, name), allowed)
    for f in new_shadow_shaders(root):
        problems.append(f"{f}: a new shadow shader in the frozen shader directories (the light and shadow code is Firestorm 7.2.5's)")
    counts = (len(frozen) + len(FROZEN_FILES), len(MIXED_FILES), len(FUNCTIONS))
    if counts[0] < FROZEN_FLOOR:
        problems.append(f"the check compared only {counts[0]} frozen files (floor {FROZEN_FLOOR}): the tag listing failed?")
    if counts[1] != EXPECTED_MIXED_FILES:
        problems.append(f"{counts[1]} mixed files in the list, {EXPECTED_MIXED_FILES} expected: update EXPECTED_MIXED_FILES with the list")
    if counts[2] != EXPECTED_FUNCTIONS:
        problems.append(f"{counts[2]} functions in the list, {EXPECTED_FUNCTIONS} expected: update EXPECTED_FUNCTIONS with the list")
    return problems, counts[0], counts[1], counts[2]


def show(name):
    ensure_tag()
    if "::" in name:
        path = function_file(name)
        old = extract_function(tag_text(path), name)
        new = extract_function(our_text(path), name)
    else:
        old, new = tag_text(name), our_text(name)
    for removed, added, following in hunks(old, new):
        print(f"{digest(removed, added, following)}  -{len(removed)} +{len(added)}  "
              f"{(added or removed)[0].strip()[:70]}  | next: {following.strip()[:50]}")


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
