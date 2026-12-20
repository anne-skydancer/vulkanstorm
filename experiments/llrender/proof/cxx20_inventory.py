# SPDX-License-Identifier: GPL-3.0-or-later
"""File-level C++20 indicators. A match never exempts the entire file from CI."""
import argparse
import csv
import io
from pathlib import Path
import re
import subprocess

from cutover import REPO, HEADERS, STRIP

OUTPUT = Path(__file__).resolve().parents[1]/'evidence/cxx20-files.csv'
STD = re.compile(r'\bstd::(?:span|as_bytes|as_writable_bytes|erase_if|erase|bit_cast|bit_ceil|bit_floor|'
                 r'bit_width|has_single_bit|popcount|count[lr]_(?:zero|one)|rot[lr]|endian|numbers|ranges|'
                 r'views|jthread|stop_token|stop_source|stop_callback|barrier|latch|counting_semaphore|'
                 r'binary_semaphore|source_location|atomic_ref|atomic_wait|atomic_notify_one|atomic_notify_all|'
                 r'format|format_to|vformat|formatter|is_constant_evaluated|remove_cvref(?:_t)?|type_identity(?:_t)?|'
                 r'in_range|to_array|make_(?:unique|shared)_for_overwrite|construct_at|assume_aligned|'
                 r'strong_ordering|weak_ordering|partial_ordering|same_as|integral|floating_point|derived_from|'
                 r'convertible_to|invocable|regular_invocable|default_initializable|totally_ordered|'
                 r'coroutine_handle|suspend_always|suspend_never)\b')
LANGUAGE = {
    'spaceship': r'<=>',
    'defaulted equality': r'\boperator\s*==\s*\([^;{}]*\)\s*(?:const\s*)?(?:noexcept\s*)?=\s*default\b',
    'explicit this with copy default': r'\[\s*=\s*,\s*this\s*(?:,|\])',
    'immediate or constant initialization': r'\b(?:consteval|constinit)\b',
    'coroutine': r'\bco_(?:await|yield|return)\b',
    'concept': r'\bconcept\s+\w+\s*=',
    'using enum': r'\busing\s+enum\s+\w',
}
# The name can also resolve to Boost, a project class, or a backport.
POSSIBLE = re.compile(r'(?:\.|->)\s*(contains|starts_with|ends_with)\s*\(')
# llselectmgr.h declares both overloads on LLObjectSelection. Match only
# that receiver immediately before this call, even in a mixed source file.
SELECTION = re.compile(r'\bLLSelectMgr\s*::\s*getInstance\s*\(\s*\)\s*->\s*'
                       r'getSelection\s*\(\s*\)\s*->\s*\Z')


def indicators(source):
    text = STRIP.sub(lambda match:'\n'*match[0].count('\n')+' ',source)
    found = {}
    def add(name,pos):
        if name not in found:
            found[name]=text.count('\n',0,pos)+1
    for hit in STD.finditer(text):
        add(hit[0],hit.start())
    for name,pattern in LANGUAGE.items():
        hit = re.search(pattern,text)
        if hit:
            add(name,hit.start())
    for hit in POSSIBLE.finditer(text):
        if hit[1]=='contains' and SELECTION.search(text,0,hit.start(1)):
            continue
        add('verify receiver '+hit[1],hit.start())
    return '; '.join(f'{name} L{line}' for name,line in sorted(found.items()))


def inventory():
    files = subprocess.check_output(['git','ls-files','-z','--cached','--others','--exclude-standard',
                                     '--','indra','experiments/llrender'],cwd=REPO).decode().split('\0')
    out = io.StringIO()
    writer = csv.writer(out,lineterminator='\n')
    writer.writerow(['path','first_occurrence_per_feature','skip_whole_file'])
    scanned = matched = 0
    for path in sorted(set(files)):
        if Path(path).suffix not in HEADERS|{'.cpp','.cxx','.cc','.mm'} or not (REPO/path).is_file():
            continue
        scanned += 1
        features = indicators((REPO/path).read_text(encoding='utf-8-sig',errors='replace'))
        if features:
            matched += 1
            writer.writerow([path,features,'no'])
    print(f'{matched} files with indicators in {scanned} sources and headers')
    return out.getvalue()


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    assert indicators('/* std::span */\n// <=>\nstd::erase_if(a,b);')=='std::erase_if L3'
    assert indicators('R"(std::format)"\n[=, this](){}')=='explicit this with copy default L2'
    assert indicators('a.contains(k);')=='verify receiver contains L1'
    selection = 'LLSelectMgr::getInstance()->getSelection()->contains(object, te);'
    assert not indicators(selection)
    assert not indicators('LLSelectMgr::getInstance()\n ->getSelection() /* face */ -> contains(object);')
    assert indicators(selection+'\nstd::set<int> ids; ids.contains(k);')=='verify receiver contains L2'
    assert indicators('other->getSelection()->contains(k);')=='verify receiver contains L1'
    assert indicators('bool operator==(const A&) const = default;')=='defaulted equality L1'
    data = inventory()
    if args.record:
        OUTPUT.write_text(data,encoding='utf-8',newline='\n')
    if OUTPUT.read_text(encoding='utf-8')!=data:
        raise SystemExit('C++20 indicators changed. Review before recording.')
