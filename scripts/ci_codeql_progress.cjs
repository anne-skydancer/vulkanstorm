// SPDX-License-Identifier: GPL-3.0-or-later
// Loaded by the sequential analysis step for runs that include C++ on the Linux runner.
'use strict';

const { execFileSync } = require('node:child_process');
const { readFileSync, readdirSync, writeSync } = require('node:fs');
const { isMainThread, Worker, workerData } = require('node:worker_threads');

// Include CPU and writes from children collected by their parents between samples.
// A worker may exit while its counters are being read. Never report a negative delta.
function sample(pid = process.pid, root = '/proc') {
    let ticks = 0, bytes = 0, disk = 0, processes = 0;
    const pending = new Set([String(pid)]);
    for (const id of pending) {
        const path = `${root}/${id}`;
        try {
            const stat = readFileSync(path + '/stat', 'utf8');
            // comm can contain spaces and parentheses. The first field after it is #3.
            const fields = stat.slice(stat.lastIndexOf(')') + 2).split(' ');
            const io = readFileSync(path + '/io', 'utf8');
            ticks += fields.slice(11, 15).reduce((sum, value) => sum + Number(value), 0);
            // wchar counts writes including pipes. Filesystems can defer or omit disk accounting.
            bytes += Number(io.match(/^wchar:\s*(\d+)/m)[1]);
            disk += Number(io.match(/^write_bytes:\s*(\d+)/m)[1]);
            processes++;
            for (const thread of readdirSync(path + '/task')) {
                const children = readFileSync(`${path}/task/${thread}/children`, 'utf8');
                for (const child of children.match(/\d+/g) || []) pending.add(child);
            }
        } catch (error) {
            if (!['ENOENT', 'ESRCH'].includes(error.code)) throw error;
        }
    }
    if (!processes) throw new Error('No process counters available');
    return { ticks, bytes, disk, processes };
}

function report(previous, current, hz, seconds) {
    const delta = (key, divisor) => current[key] < previous[key] ? 'unavailable'
        : ((current[key] - previous[key]) / divisor).toFixed(1);
    return `CodeQL | last ${seconds}s | CPU seconds ${delta('ticks', hz)}` +
        ` | writes incl. pipes (MiB) ${delta('bytes', 1048576)}` +
        ` | disk writes (MiB) ${delta('disk', 1048576)} | live processes ${current.processes}`;
}

function monitor() {
    const hz = Number(execFileSync('getconf', ['CLK_TCK'], { timeout: 5000 }));
    let previous = sample(), start = performance.now();
    // Write directly so synchronous work on the action's main thread cannot delay output.
    writeSync(1, 'CodeQL | reporting process tree activity every 60s\n');
    setInterval(() => {
        const current = sample(), now = performance.now();
        writeSync(1, report(previous, current, hz, Math.round((now - start) / 1000)) + '\n');
        previous = current;
        start = now;
    }, 60000);
}

if (!isMainThread && workerData === 'codeql-progress') {
    monitor();
} else if (isMainThread && process.env.NODE_OPTIONS === '--require=./scripts/ci_codeql_progress.cjs') {
    // Limit the observer to the action itself. It must never hold up or fail the action.
    delete process.env.NODE_OPTIONS;
    try {
        const observer = new Worker(__filename, { workerData: 'codeql-progress', execArgv: [] });
        observer.on('error', () => console.log('CodeQL activity reporting unavailable'));
        observer.unref();
    } catch {
        console.log('CodeQL activity reporting unavailable');
    }
}

module.exports = { sample, report };
