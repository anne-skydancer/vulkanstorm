#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stream CMake builds with the same progress lines on Windows and Linux."""
from pathlib import PureWindowsPath
import os
import queue
import re
import subprocess
import sys
import threading
import time


def progress(line):
    """Recognize build commands only. Leave diagnostics and test output intact."""
    # MSBuild's ClangCL toolset omits source names at normal CI verbosity.
    # /showFilenames is rejected under ThinLTO and /WX. Read the actual command.
    command = re.match(r'^\s*(?:\d+>)?\s*"?[^"]*?[/\\](clang-cl|llvm-lib|lld-link)\.exe"?\s+(.*)', line, re.I)
    if command:
        tool, args = command.groups()
        if tool.lower() == 'clang-cl' and args.startswith('/c '):
            sources = re.findall(r'(?:^|\s)("[^"]+\.(?:cpp|cxx|cc|c)"|[^\s"]+\.(?:cpp|cxx|cc|c))(?=\s|$)', args, re.I)
            for source in sources:
                yield 'Compiling', PureWindowsPath(source.strip('"')).name
        elif tool.lower() in ('llvm-lib', 'lld-link'):
            output = re.search(r'(?:^|\s)/OUT:("[^"]+"|\S+)', args, re.I)
            if output:
                verb = 'Archiving' if tool.lower() == 'llvm-lib' else 'Linking'
                yield verb, PureWindowsPath(output[1].strip('"')).name
        return

    # CMake Unix Makefiles report the object path, including the original suffix.
    build = re.match(r'^\[\s*\d+%\] Building (?:C|CXX) object (.+)\.(?:o|pch)$', line)
    if build:
        yield 'Compiling', build[1].rsplit('/', 1)[-1]
    link = re.match(r'^\[\s*\d+%\] Linking (?:C|CXX) (static library|shared library|shared module|executable) (.+)$', line)
    if link:
        yield 'Archiving' if link[1] == 'static library' else 'Linking', link[2].rsplit('/', 1)[-1]


def stream(command, interval=60):
    # A blocking read alone can't report long, silent links on Windows.
    lines = queue.Queue()

    def read_output(pipe):
        try:
            for line in pipe:
                lines.put(line.rstrip('\n'))
        finally:
            lines.put(None)

    start = last_output = time.monotonic()
    last_step = 'Starting CMake'
    compiled = 0

    def report(message):
        seconds = int(time.monotonic() - start)
        print(f'[{seconds // 60:02}:{seconds % 60:02}] {message}', flush=True)

    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, errors='replace') as process:
        reader = threading.Thread(target=read_output, args=(process.stdout,))
        reader.start()
        while True:
            try:
                line = lines.get(timeout=interval)
            except queue.Empty:
                quiet = int(time.monotonic() - last_output)
                report(f'No build output for {quiet}s. Last step: {last_step}')
                continue
            if line is None:
                break
            last_output = time.monotonic()
            events = list(progress(line))
            if not events:
                print(line, flush=True)
            for verb, name in events:
                if verb == 'Compiling':
                    compiled += 1
                    verb += f' #{compiled}'
                last_step = f'{verb} {name}'
                report(last_step)
        reader.join()
        result = process.wait()
    report(f'CMake exited with code {result}. Compile commands: {compiled}')
    return result


if __name__ == '__main__':
    args = ['cmake', '--build', *sys.argv[1:]]
    if os.name == 'nt':
        args.extend(['--', '/v:minimal', '/clp:ShowCommandLine'])
    sys.exit(stream(args))
