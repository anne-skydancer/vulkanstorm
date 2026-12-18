# SPDX-License-Identifier: GPL-3.0-or-later
#requires -Version 7.2
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$files = @('README.md') + @(Get-ChildItem -LiteralPath $root -Filter '0*.md' -File | Sort-Object Name | ForEach-Object Name)
$titles = @('Decisions','Firestorm oracle','Architecture','Frame contracts','GL, Slang and Vulkan','Point shadows','Migration','Evidence','M0 and M1')
if ($files.Length -ne $titles.Length) { throw 'Unexpected chapter count' }
$nav = [Text.StringBuilder]::new()
$body = [Text.StringBuilder]::new()
for ($i=0; $i -lt $files.Length; $i++) {
    $id = 'part-' + $i
    $number = $i.ToString('00')
    $html = (ConvertFrom-Markdown -Path (Join-Path $root $files[$i])).Html
    $html = $html -replace '<!-- SPDX[^\n]*\n',''
    $html = $html -replace '<h([123]) id="',('<h$1 id="part' + $i + '-')
    $html = $html -replace '<p><a href="README.md">Design index</a>.*?</p>', ''
    $html = $html.Replace('<table>','<div class="overflow"><table>').Replace('</table>','</table></div>')
    for ($j=0; $j -lt $files.Length; $j++) {
        $html = $html.Replace(('href="' + $files[$j] + '"'),('href="#part-' + $j + '"'))
        $html = $html.Replace(('href="' + $files[$j] + '#'),('href="#part' + $j + '-'))
    }
    [void]$nav.AppendLine(('<a href="#{0}"><b>{1}</b>{2}</a>' -f $id,$number,$titles[$i]))
    [void]$body.AppendLine(('<section id="{0}"><div class="kicker">{1} &nbsp; / &nbsp; {2}</div>' -f $id,$number,$titles[$i]))
    [void]$body.AppendLine($html)
    [void]$body.AppendLine('</section>')
}
$template = @'
<!doctype html>
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Vulkanstorm · Renderer architecture and qualification</title>
<style>
:root{color-scheme:light dark;--paper:#fcfcf9;--ink:#172b32;--sub:#415763;--accent:#056157;--faint:#e8f2ef;--rule:#d6e0df;--code:#edf1f1}
@media(prefers-color-scheme:dark){:root{--paper:#132127;--ink:#e7eeed;--sub:#b1c7ce;--accent:#83ded2;--faint:#203936;--rule:#35484f;--code:#24353d}}
*{box-sizing:border-box}
body{margin:0;background:var(--paper);color:var(--ink);font:16px/1.61 "Segoe UI",system-ui,sans-serif}
main{width:min(1330px,100%);margin:auto;padding:0 4%;display:grid;grid-template-columns:212px minmax(0,1fr);gap:5%}
nav{position:sticky;align-self:start;top:3.3rem;display:grid;gap:.45rem;margin-top:3.3rem;font-size:.92rem}
nav a{display:flex;align-items:baseline;color:var(--sub);text-decoration:none;padding:.25rem 0}
nav a:hover,nav a:focus-visible{color:var(--accent);text-decoration:underline}
nav b{font:12px Consolas,monospace;color:var(--accent);width:32px}
nav strong{font-size:1.26rem;letter-spacing:-.03em}
nav small{display:block;color:var(--sub);margin:-.25rem 0 1.4rem}
section{padding:3.4rem 0 1.4rem;border-top:1px solid var(--rule)}
section:first-child{border-top:none}
.kicker{font-size:12px;font-weight:650;letter-spacing:.13em;text-transform:uppercase;color:var(--accent)}
h1,h2,h3{line-height:1.2;font-weight:650;text-wrap:balance}
h1{font-size:clamp(1.95rem,3vw,2.9rem);letter-spacing:-.035em;margin:.75rem 0 1.6rem}
h2{font-size:1.55rem;letter-spacing:-.018em;margin:2.1rem 0 .65rem}
h3{font-size:1.15rem;margin:1.8rem 0 .5rem}
p,li{max-width:84ch;overflow-wrap:anywhere}
li{margin-bottom:.65em}
a{color:var(--accent);text-underline-offset:.2em}
code{font: .89em/1.5 Consolas,monospace;overflow-wrap:anywhere;background:var(--code);padding:.06em .23em;border-radius:3px}
pre{background:var(--code);padding:1.15rem;overflow:auto;line-height:1.25}
pre code{font:14px/1.28 "Cascadia Mono",Consolas,monospace;padding:0;white-space:pre}
.overflow{overflow:auto;margin:1.4rem 0}
table{width:100%;border-collapse:collapse;font-size:.92rem;line-height:1.5}
th,td{text-align:left;padding:.8em .94em;border-bottom:1px solid var(--rule);vertical-align:top;overflow-wrap:break-word}
th{background:var(--faint);font-weight:650}
td:first-child{font-weight:550;min-width:8rem}
td code{overflow-wrap:anywhere}
#part-0 p:first-of-type{color:var(--accent)}
#part-0 p:nth-of-type(2){font-size:1.12rem}
@media(max-width:900px){main{display:block;padding:0 5%}nav{position:static;display:flex;flex-wrap:wrap;gap:.3rem 1rem;margin:1.6rem 0}nav strong,nav small{width:100%;margin-bottom:0}section{padding-top:2rem}th,td{min-width:10rem}td:first-child{min-width:7rem}}
@media print{body{font-size:10pt}main{display:block;padding:0}nav{display:none}section{break-before:page;border:0;padding:0}section:first-child{break-before:auto}tr,pre{break-inside:avoid}h1,h2,h3{break-after:avoid}.overflow,pre{overflow:visible}pre code{font-size:8pt;white-space:pre-wrap}a{color:inherit}td,th{font-size:9pt;min-width:0!important;padding:.5em}}
</style></head>
<body><main>
<nav aria-label="Contents"><strong>Vulkanstorm</strong><small>Renderer study · 18 Dec 2026</small>
@nav@
</nav>
<article>
@body@
</article></main></body></html>
'@
$html = $template.Replace('@nav@',$nav.ToString()).Replace('@body@',$body.ToString())
[IO.File]::WriteAllText((Join-Path $root 'Renderer.html'),$html,[Text.UTF8Encoding]::new($false))
