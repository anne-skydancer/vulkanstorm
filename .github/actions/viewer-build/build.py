#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Report completed Clang outputs consistently for Visual Studio and Unix Makefiles."""
from collections import Counter
import os
from pathlib import Path, PureWindowsPath
import queue
import re
import subprocess
import sys
import threading
import time
import xml.etree.ElementTree as ET


def stamp(path):
    try:
        info = path.stat()
        if info.st_size:
            return info.st_mtime_ns, info.st_size
    except OSError:
        pass
    return None


def target_objects(directory, config):
    """Read the selected configuration's CMake object paths, including precompiled headers."""
    project = directory.parent.parent / (directory.stem + '.vcxproj')
    if project.is_file():
        for item in ET.parse(project).findall('.//{*}ClCompile[@Include]'):
            if any(ex.text == 'true' and (not ex.get('Condition') or f"'{config}|" in ex.get('Condition'))
                   for ex in item.findall('{*}ExcludedFromBuild')):
                continue
            source = PureWindowsPath(item.get('Include'))
            yield project.parent / directory.name / config / (source.stem + '.obj'), source.name
    elif (directory / 'build.make').is_file():
        # The path in the progress recipe is relative to the top-level build directory.
        makefile = (directory / 'build.make').read_text(encoding='utf-8', errors='replace')
        recipe = r'"Building (?:C|CXX) object ([^"]+\.(?:o|pch))"[^\n]*\n([^\n]*)'
        for output, command in re.findall(recipe, makefile):
            relative = output.split(f'CMakeFiles/{directory.name}/')[-1]
            # CMake replaces spaces in object paths. Use the actual source name when available.
            source = re.search(r' -c ("[^"]+"|\S+)', command)
            name = Path(source[1].strip('"')).name if source else Path(relative).stem
            yield directory / relative, name


def object_key(output):
    # The driver reports a path relative to the project, even in a parallel build.
    match = re.search(r'(?:^|/)([^/]+\.dir/.+)$', str(output).replace('\\', '/'))
    return os.path.normcase(match[1]) if match else None


class Progress:
    def __init__(self, build, config):
        self.objects = {}
        self.totals = Counter()
        self.incremental = set()
        self.counts = Counter()
        self.completed = 0
        self.last_object = None
        index = build / 'CMakeFiles' / 'TargetDirectories.txt'
        if not index.is_file():
            return
        for line in index.read_text(encoding='utf-8').splitlines():
            directory = Path(line)
            target = directory.stem
            for path, source in target_objects(directory, config):
                previous = stamp(path)
                if previous:
                    # An incremental build can skip arbitrary inputs. Never show a false percentage.
                    self.incremental.add(target)
                self.objects[object_key(path)] = (target, path, source, previous)
                self.totals[target] += 1

    def finished(self, output):
        # Clang also reports failed attempts. Require a changed, nonempty output
        # and consume it only once. Skipped and stale objects don't count.
        key = object_key(output)
        if key not in self.objects:
            return None
        target, path, source, previous = self.objects[key]
        current = stamp(path)
        if not current or current == previous:
            return None
        del self.objects[key]
        self.last_object = time.monotonic()
        self.completed += 1
        self.counts[target] += 1
        done, total = self.counts[target], self.totals[target]
        fraction = f'{done}/{total} {100 * done / total:.1f}%' if target not in self.incremental else f'{done} rebuilt'
        return f'{target} [{fraction}] Completed {source}'

    def message(self, line):
        # CC_PRINT_PROC_STAT is emitted by the pinned Clang driver after each
        # compiler job. A command line or Make progress banner only announces work.
        stat = re.match(r'^\s*(?:\d+>)?\s*clang(?:-cl|\+\+|-\d+)?(?:\.exe)?: output=(.+), total=[\d.]+ ms, user=', line, re.I)
        if stat:
            return self.finished(stat[1]) or line
        command = re.match(r'^\s*(?:\d+>)?\s*"?[^"]*?[/\\](clang-cl|llvm-lib|lld-link)\.exe"?\s+(.*)', line, re.I)
        if command:
            tool, args = command.groups()
            if tool.lower() == 'clang-cl' and args.startswith('/c '):
                sources = re.findall(r'(?:^|\s)("[^"]+\.(?:cpp|cxx|cc|c)"|[^\s"]+\.(?:cpp|cxx|cc|c))(?=\s|$)', args, re.I)
                if len(sources) == 1:
                    return 'Scheduled ' + PureWindowsPath(sources[0].strip('"')).name
                if sources:
                    return f'Scheduled batch of {len(sources)} sources'
            elif tool.lower() in ('llvm-lib', 'lld-link'):
                output = re.search(r'(?:^|\s)/OUT:("[^"]+"|\S+)', args, re.I)
                if output:
                    verb = 'Archiving' if tool.lower() == 'llvm-lib' else 'Linking'
                    return f'{verb} ' + PureWindowsPath(output[1].strip('"')).name

        build = re.match(r'^\[\s*\d+%\] Building (?:C|CXX) object (.+)\.(o|pch)$', line)
        if build:
            item = self.objects.get(object_key(build[1] + '.' + build[2]))
            return 'Scheduled ' + (item[2] if item else Path(build[1]).name)
        link = re.match(r'^\[\s*\d+%\] Linking (?:C|CXX) (static library|shared library|shared module|executable) (.+)$', line)
        if link:
            verb = 'Archiving' if link[1] == 'static library' else 'Linking'
            return f'{verb} ' + Path(link[2]).name
        built = re.match(r'^(?:\[\s*\d+%\] Built target (.+)|\s*(?:\d+>)?([^\s]+)\.vcxproj -> .+)$', line)
        if built:
            return 'Built target ' + (built[1] or line.strip().replace('.vcxproj ->', ' ->', 1))
        if re.match(r'^\s*(?:\d+>)?\s*(?:[A-Za-z]:|/|\.\.?/)[^\r\n]*?[/\\]viewer_manifest.py --actions=', line):
            actions = line.split('viewer_manifest.py --actions=', 1)[1].split()
            if actions:
                return ('Packaging' if 'package' in actions[0] else 'Staging') + ' viewer runtime'
        return None

    def heartbeat(self, now, quiet):
        age = f' | last object {int(now - self.last_object)}s ago' if self.last_object else ''
        return f'No build output for {int(quiet)}s | {self.completed} objects completed{age} | {runner_activity()}'


def runner_activity():
    """Sample runner-wide activity only during silence. A failed sample must not abort the build."""
    try:
        if os.name == 'nt':
            script = """
            $ErrorActionPreference = 'Stop'
            $tools = Get-Process -Name clang-cl,lld-link,llvm-lib,iscc -ErrorAction SilentlyContinue
            $cpu = Get-CimInstance Win32_PerfFormattedData_PerfOS_Processor -Filter "Name='_Total'"
            $os = Get-CimInstance Win32_OperatingSystem
            $names = ($tools | Group-Object ProcessName | ForEach-Object {"$($_.Name)=$($_.Count)"}) -join ' '
            "Runner CPU $($cpu.PercentProcessorTime)% | available $([int]($os.FreePhysicalMemory / 1024)) MiB | tools [$names]"
            """
            return subprocess.check_output(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', script],
                                           stderr=subprocess.DEVNULL, text=True, timeout=8).strip()

        def cpu_times():
            times = [int(n) for n in Path('/proc/stat').read_text().splitlines()[0].split()[1:9]]
            return sum(times), times[3] + times[4]

        start, idle = cpu_times()
        time.sleep(0.2)
        end, rest = cpu_times()
        if end == start:
            return 'Runner activity unavailable'
        cpu = 100 * (1 - (rest - idle) / (end - start))
        available = int(re.search(r'MemAvailable:\s+(\d+)', Path('/proc/meminfo').read_text())[1]) // 1024
        processes = subprocess.check_output(['ps', '-eo', 'comm='], text=True, timeout=5).splitlines()
        tools = Counter(p for p in processes if p.startswith(('clang', 'ld.lld', 'lld', 'llvm-ar', 'xz', 'tar')))
        names = ' '.join(f'{name}={count}' for name, count in tools.items())
        return f'Runner CPU {cpu:.0f}% | available {available} MiB | tools [{names}]'
    except (OSError, subprocess.SubprocessError, ValueError, IndexError, TypeError):
        return 'Runner activity unavailable'


def stream(command, progress, interval=60):
    lines = queue.Queue()

    def read_output(pipe):
        try:
            for line in pipe:
                lines.put(line.rstrip('\n'))
        finally:
            lines.put(None)

    start = last_output = time.monotonic()

    def report(message):
        seconds = int(time.monotonic() - start)
        print(f'[{seconds // 60:02}:{seconds % 60:02}] {message}', flush=True)

    env = dict(os.environ, CC_PRINT_PROC_STAT='1')
    env.pop('CC_PRINT_PROC_STAT_FILE', None)
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
                          text=True, errors='replace') as process:
        reader = threading.Thread(target=read_output, args=(process.stdout,))
        reader.start()
        while True:
            try:
                line = lines.get(timeout=interval)
            except queue.Empty:
                now = time.monotonic()
                report(progress.heartbeat(now, now - last_output))
                continue
            if line is None:
                break
            last_output = time.monotonic()
            message = progress.message(line)
            if message is None:
                print(line, flush=True)
            else:
                report(message)
        reader.join()
        result = process.wait()
    report(f'CMake exited with code {result}. Objects completed: {progress.completed}')
    return result


if __name__ == '__main__':
    args = ['cmake', '--build', *sys.argv[1:]]
    config = args[args.index('--config') + 1] if '--config' in args else 'Debug'
    if os.name == 'nt':
        # Schedule individual ClangCL invocations within the same parallelism budget as Make.
        jobs = int(args[args.index('--parallel') + 1]) if '--parallel' in args else 3
        args.extend(['--', '/v:minimal', '/clp:ShowCommandLine', '/p:UseMultiToolTask=true',
                     '/p:EnforceProcessCountAcrossBuilds=true', f'/p:CL_MPCount={jobs}', f'/p:MultiProcMaxCount={jobs}'])
    sys.exit(stream(args, Progress(Path(args[2]), config)))
