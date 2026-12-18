# SPDX-License-Identifier: GPL-3.0-or-later
"""Map paths and symbol presence only. Deliberately never output program text."""
from pathlib import Path
import collections
import csv
import io
import re
import subprocess
import sys

TAG = 'Firestorm_Release_7.2.5.81788'
ORACLE = '4ac201fdc56127de27de34567286885f4e75d194'
TARGET = '0fae08008da80a4f08343c72926aa8c87b3907c8'
ROOT = Path(__file__).resolve().parents[1]
GROUPS = {
    'context': r'gl[A-Z][A-Za-z0-9]+[[:space:]]*\(|wgl[A-Z][a-zA-Z0-9_]+|glX[A-Z][a-zA-Z0-9_]+|SDL_GL_[a-zA-Z_]+',
    'device': r'gGL|LLRender|LLRenderTarget|LLVertexBuffer|LLGLState|LLGLManager|LLGLDepthTest|LLGL[A-Z][a-zA-Z]*Scope',
    'images': r'LLImageGL|LLGLTexture|LLTexUnit|LLCubeMap(Array)?|LLTextureManagerBridge',
    'programs': r'LLGLSLShader|LLShaderMgr|LLViewerShaderMgr|gViewerShaderMgr',
    'ui': r'LLFontGL|LLUIImage|LLFontVertexBuffer',
    'scene': r'gPipeline|LLPipeline|LLDrawPool[A-Za-z]*|LLRenderPass|LLCullResult|LLDrawInfo',
}
BOUNDARIES = {
    'llviewerdisplay','llviewerwindow','llappviewer','pipeline','llviewershadermgr','llviewercamera',
    'llspatialpartition','llviewerobjectlist','llvovolume','llvoavatar','llface','gltfscenemanager',
    'lltexturecache','lltexturefetch','llviewermedia','llviewertexture','llviewertexturelist',
    'llmeshrepository','lldynamictexture','llreflectionmapmanager','llheroprobemanager','llvlcomposition',
    'llviewerpartsim','llenvironment','llsnapshotlivepreview','llselectmgr','llagentcamera','llviewertexlayer',
    'llvieweroctree','llskinningutil','llviewerjointmesh','llhudrender','llviewercontrol','llfeaturemanager',
    'llviewertextureanim','llgltfmateriallist','llviewerwearable','llviewerregion','llviewerparceloverlay',
}
SHADER = 'indra/newview/app_settings/shaders/'


def git(*args):
    return subprocess.check_output(['git', *args],text=True,encoding='utf-8').splitlines()


def route(path, groups):
    stem = Path(path).stem.lower()
    if '/tests/' in path or '/integration_tests/' in path:
        return 'Fixture'
    if '/llrender/' in path:
        return next(v for k,v in [
            ('llfont|lluiimage|llrender2d','Overlay'),('llrendernavprim|llrendersphere','Tools'),
            ('llglslshader|llshadermgr|llshadersource','Shader'),('llgltexture|llimagegl|lltexture','Image'),
            ('llpostprocess','Post'),('llcubemap|llrendertarget','Targets'),
            ('llvertexbuffer','Geometry'),('^llrender$','Encoder'),('.*','Device')]
                    if re.search(k,stem))
    if '/llwindow/' in path:
        return 'Surface'
    if '/llui/' in path:
        return 'Overlay'
    if '/llappearance/' in path:
        return 'Avatar'
    if '/gltf/' in path:
        return 'SurfaceMaterial'
    for k,v in [
        ('llslangcluster','Light'),('ll(localshadows|projectorshadows|shadowdirtyfeed)','Shadows'),
        ('llskinpalettessbo','Avatar'),('ll(cloudshadow|volumetriccloud|atmospherelut)','Sky'),
        ('llstochastic','Alpha'),('^ll(primitive|viewermessage|viewergenericmessage)','Geometry'),
        ('animationexplorer|fsjointrotate|ll(fasttimerview|perfstats|statslistener|viewerstats|textureview)','Tools'),
        ('^llmaterialeditor','SurfaceMaterial'),('^llfilepicker','Surface'),
        ('^ll(colorswatch|inspecttexture|inventorylistitem|joystickbutton|mutelist|outfitgallery|progressview|scripteditor|tracker|worldmipmap)|fsconsoleutils','Overlay'),
        ('^llviewerwindow|^llappviewer|^llstartup|^llfeaturemanager|^llglsandbox','Surface'),
        ('^llviewershadermgr','Shader'),('^ll(heroprobe|reflection)','Probe'),
        ('^ll(drawpoolwater|vowater)','Water'),('environment|atmospher|sky|^llsettingsvo','Sky'),
        ('^ll(drawpoolterrain|terrain|vlcomposition|surface|vosurface|votree|vograss|drawpooltree)','Land'),
        ('snapshot|360capture|thumbnail|^llpreview|modelpreview|imagepreview|dynamictexture|gltfmaterialpreview','Aux'),
        ('^ll(drawpoolalpha|vopart|viewerpart|sprite|flexible)','Alpha'),
        ('^ll(viewerjoint|viewertexlayer|viewerwearable|voavatar|uiavatar|controlavatar|drawpoolavatar|skinning)','Avatar'),
        ('^ll(viewertexture|texture(fetch|cache)|viewermedia|localbitmap)','Image'),
        ('^ll(drawpool(bump|materials|pbropaque|simple)|gltf|fetchedgltf|localgltf)|^gltf','SurfaceMaterial'),
        ('^ll(drawable|face|vovolume|meshrepository|viewerobject|vieweroctree|spatialpartition|viewercamera|agentcamera|world$|viewerregion|drawpool$)|^vjlocalmesh','Geometry'),
        ('^ll(hud|viewerparcel|voicevisualizer|worldmap|netmap)','Overlay'),
        ('^ll(manip|tool|select|debug|box|cylinder|scenemonitor|sceneview)|^qtool|^fsmanip|pathing','Tools'),
        ('^rlv','Policy'),('pipeline|^llviewerdisplay|^llviewercontrol|^llagent$','Frame')]:
        if re.search(k,stem):
            return v
    if groups <= {'ui'} or re.search('floater|panel|menu|chat|ctrl|^pie|^lltool',stem):
        return 'Overlay'
    raise ValueError('unrouted '+path)


def shader_route(path):
    name = path.removeprefix(SHADER).lower()
    for k,v in [
        ('shadow','Shadows'),('stochastic','Alpha'),
        ('bindings.slang|manifest.json|fullscreentri|fullscreen_tri','Shader'),
        ('/lights/|brdf.slang|cluster','Light'),
        ('error[fv]|benchmark','Shader'),('rlv','Policy'),
        ('irradiance|radiance|reflectionprobe|reflectionmip','Probe'),('water','Water'),
        ('/post/|/effects/|/deferred/(cas|smaa|cof|dof|post|tonemap|luminance|fxaa|exposure)|glowcombine','Post'),
        ('preview','Aux'),('occlusion','Geometry'),('highlight|debug|pathfinding','Tools'),
        ('/interface/','Overlay'),('/windlight/|clouds|moon|haze|stars|sky|sundisc','Sky'),
        ('tree|terrain','Land'),('/avatar/|avatar|impostor|skin','Avatar'),
        ('alphav|/alpha[fv]|pbralpha','Alpha'),
        ('light|genbrdf|aoutil|screenspacerefl','Light'),
        ('/environment/srgb','Image')]:
        if re.search(k,name):
            return v
    return 'SurfaceMaterial'


def program_route(label):
    for k,v in [
        ('shadow','Shadows'), ('terrain|tree','Land'),('hud|^ui |clip shader|draw color|solid color','Overlay'),
        ('avatar|impostor','Avatar'),('water','Water'),('highlight|debug|pathfinding','Tools'),
        ('occlusion','Geometry'),('probe|radiance|reflection mip|environment map','Probe'),
        ('windlight|haze|star program','Sky'),('preview|snapshot','Aux'),('rlva','Policy'),
        ('multi(light|spot)|spotlight|deferred (blur light|light|sun|soften)|brdf|screen space','Light'),
        ('fxaa|smaa|luminance|sharpening|exposure|post|dof|cof|glow combine|gamma|visualization','Post'),
        ('alpha shader|alpha impostor','Alpha'),('copy|texture (filter|compare)','Targets'),
        ('benchmark','Shader')]:
        if re.search(k,label.lower()):
            return v
    return 'SurfaceMaterial'


def make_csv(rows):
    out = io.StringIO()
    csv.writer(out,lineterminator='\n').writerows(rows)
    return out.getvalue()


def scan(rev):
    tree = {row.split('\t')[1]: row.split()[2] for row in git('ls-tree','-r',rev,'--','indra')}
    hits = collections.defaultdict(set)
    for group, regex in GROUPS.items():
        for path in git('grep','-IlE',r'\b('+regex+')',rev,'--','indra/*.cpp','indra/*.mm','indra/*.c'):
            hits[path.split(':',1)[1]].add(group)
    rows = [('path','blob','scope','indicators','first_review_owner')]
    for path,blob in sorted(tree.items()):
        if path.startswith('indra/llrender/'):
            bucket = 'library'
        elif path.startswith(SHADER) or '/app_settings/shaders_slang/' in path:
            bucket = 'shader'
        elif path in hits:
            bucket = 'candidate'
        elif path.startswith('indra/newview/') and Path(path).stem in BOUNDARIES and path.endswith('.cpp'):
            bucket = 'boundary'
        else:
            continue
        owner = shader_route(path) if bucket=='shader' else route(path,hits[path])
        rows.append((path,blob,bucket,' '.join(sorted(hits[path])),owner))
    return rows


def inventory():
    if git('rev-parse',TAG+'^{commit}') != [ORACLE]:
        raise ValueError('Firestorm pin mismatch')
    paths = scan(ORACLE)
    target = scan(TARGET)
    labels = (ROOT/'evidence'/'programs.csv').read_text(encoding='utf-8')
    programs = list(csv.reader(io.StringIO(labels)))[1:]
    if len(programs)!=209 or any(program_route(label)!=owner or int(i)!=k
                                for k,(i,label,owner) in enumerate(programs,1)):
        raise ValueError('reference program inventory')
    a = {row[0]:row[1:] for row in paths[1:]}
    b = {row[0]:row[1:] for row in target[1:]}
    delta = [('path','scope_difference','target_blob','target_indicators','first_review_owner')]
    for path in sorted(a.keys() | b.keys()):
        if a.get(path)==b.get(path):
            continue
        status = 'only-in-target-scan' if path not in a else 'only-in-oracle-scan' if path not in b else 'different'
        delta.append((path,status,b[path][0] if path in b else '',b[path][2] if path in b else '',
                      (b.get(path) or a[path])[-1]))
    return {'oracle.csv': make_csv(paths), 'migration-delta.csv': make_csv(delta)}


if __name__ == '__main__':
    for name,data in inventory().items():
        file = ROOT/'evidence'/name
        if sys.argv[1:] == ['--record']:
            file.write_text(data,encoding='utf-8',newline='\n')
        elif data != file.read_text(encoding='utf-8'):
            raise ValueError(name+' drift')
        print(name,len(data.splitlines())-1)
